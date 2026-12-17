#pragma once
// Modelo do concerto e motor de áudio. Regra de threads: a estrutura (listas) só é
// alterada na thread de mensagens, com `lock`; o áudio usa tryLock e nunca espera.
#include <juce_audio_devices/juce_audio_devices.h>
#include "Common.h"
#include "Multitrack.h"
#include "Sequencer.h"
#include "Style.h"

namespace cl
{
constexpr int numAux = 4;        // canais auxiliares do concerto (sends A–D)
constexpr int tunerSize = 16384;

struct Slot
{
    juce::PluginDescription desc;
    std::unique_ptr<juce::AudioPluginInstance> plugin;   // nulo = plug-in ausente
    juce::MemoryBlock missingState;                      // preservado se o plug-in não abrir
    std::atomic<bool> bypass { false };
    juce::AudioBuffer<float> scratch;
    std::unique_ptr<juce::DocumentWindow> window;        // declarado por último: fecha antes do plug-in

    ~Slot() { window.reset(); }
};

struct Strip
{
    Strip() { for (int i = 0; i < 128; ++i) drumMap[(size_t) i] = (signed char) i; }

    juce::String name;
    bool isAudio = false;
    int audioInput = 0;          // primeiro canal de entrada
    bool audioStereo = false;
    bool isAux = false;
    std::vector<std::unique_ptr<Slot>> slots;   // instrumento: slot 0 é o instrumento

    std::atomic<float> gainDb { 0.0f }, pan { 0.0f }, peak { 0.0f };
    std::atomic<int> output { route::main };
    std::atomic<bool> mute { false }, solo { false }, sustain { true };
    std::atomic<int> midiChannel { 0 }, keyLow { 0 }, keyHigh { 127 }, velLow { 1 }, velHigh { 127 }, transpose { 0 };

    std::array<std::atomic<float>, numAux> auxSend {};
    std::atomic<bool> useMod { true }, useBend { true };
    std::atomic<int> velCurve { 0 };       // 0 normal, 1 leve, 2 pesada, 3 fixa
    std::atomic<juce::uint32> colour { 0 };   // 0 = cor automática pela posição do canal
    std::atomic<int> arrangerTrack { 0 };     // 0 = toca o que você toca; 1–8 = recebe só essa faixa do arranjador

    // Mapa de bateria: nota que chega -> nota que o VST espera (-1 = não toca). Para faixas de bateria do arranjo.
    std::array<std::atomic<signed char>, 128> drumMap {};
    std::atomic<bool> drumMapOn { false };
    std::atomic<int> previewNote { -1 };      // pedido da interface para ouvir uma nota

    ArpSettings arpSettings;                  // arpejador do canal
    DrumSequencer seq;                        // piano roll de bateria do canal

    // somente thread de áudio
    ArpState arp;
    juce::MidiBuffer arpMidi, seqMidi, seqRouted;
    int previewHeld = -1, previewSamples = 0;
    std::array<std::array<juce::int16, 128>, 16> held {};   // nota enviada + 1
    int heldCount = 0;
    juce::MidiBuffer midi, slotMidi;
};

// Estado dos canais de um patch (volume, pan, mute, solo e efeitos ligados), guardado por nome:
// Verse, Chorus, Bridge… A ordem dos canais e dos slots é a do patch.
struct Snapshot
{
    struct Channel { float gainDb = 0.0f, pan = 0.0f; bool mute = false, solo = false; std::vector<bool> bypass; };
    juce::String name;
    std::vector<Channel> channels;
};

struct Patch
{
    juce::String name { "Novo patch" };
    double bpm = 0.0;            // 0 = mantém o andamento atual
    std::vector<std::unique_ptr<Strip>> strips;
    int program = -1, bank = -1;          // -1 = pela ordem da lista / qualquer banco
    std::atomic<int> transpose { 0 };
    // Tom em que se toca e tom que se ouve (0 = Dó … 11 = Si); a diferença transpõe o patch.
    std::atomic<int> playIn { 0 }, hearIn { 0 };
    std::vector<Snapshot> snapshots;
    int snapshot = -1;                    // último chamado, só para destacar na tela
    int keyShift() const
    {
        const int d = ((hearIn.load() - playIn.load()) % 12 + 12) % 12;
        return d > 6 ? d - 12 : d;
    }
    int beats = 0;                        // tempos por compasso; 0 = mantém
    juce::uint32 colour = 0;
    juce::String notes, track;            // base de playback (caminho do arquivo)
    std::atomic<bool> instantSilence { false };
    std::atomic<float> trackDb { 0.0f };
    bool trackLoop = false, trackAuto = false;

    // somente thread de áudio
    juce::int64 releasedSamples = 0, silentSamples = 0;
    bool cutting = false;
};

struct Set
{
    juce::String name { "Set" };
    std::vector<std::unique_ptr<Patch>> patches;
};

// Um controle MIDI pode ter várias ações; low > high inverte o curso.
struct Mapping
{
    int cc = 0;
    juce::String target;
    float low = 0.0f, high = 1.0f;
};

struct Concert
{
    juce::String name { "Novo concerto" };
    std::vector<std::unique_ptr<Set>> sets;
    std::unique_ptr<Patch> global = std::make_unique<Patch>();   // canais sempre ativos
    std::atomic<float> masterDb { 0.0f };
    std::unique_ptr<Patch> aux = std::make_unique<Patch>();      // um canal por send
    std::unique_ptr<Patch> arrangerStrips = std::make_unique<Patch>();   // canais do modo Arranjo (só soam nele)
    std::vector<Mapping> mappings;
    std::vector<std::unique_ptr<Song>> songs;                    // modo VS

    struct Arranger
    {
        juce::String stylePath, folder;   // estilo aberto e pasta de estilos
        int split = 54;           // teclas abaixo disto (Fá#2) formam o acorde
        bool sync = false;        // Sync Start: começa ao tocar o primeiro acorde
        bool enabled = false;
    } arranger;

    std::vector<Patch*> everyPatch() const
    {
        auto result = allPatches();
        result.push_back (global.get());
        result.push_back (aux.get());
        result.push_back (arrangerStrips.get());
        return result;
    }

    std::vector<Patch*> allPatches() const
    {
        std::vector<Patch*> result;
        for (auto& s : sets)
            for (auto& p : s->patches)
                result.push_back (p.get());
        return result;
    }
};

//==============================================================================
class Engine : public juce::AudioIODeviceCallback,
               public juce::MidiInputCallback,
               public juce::AudioPlayHead
{
public:
    Engine();
    ~Engine() override;

    juce::CriticalSection lock;
    std::unique_ptr<Concert> concert;
    juce::MidiMessageCollector collector;

    // Chamados na thread de mensagens pelas ações MIDI.
    std::function<void (int)> onProgramChange;
    std::function<void (int, int)> onMappedController;

    std::atomic<double> bpm { 120.0 };
    std::atomic<bool> metronome { false };
    std::atomic<int> clickOutput { route::main };
    std::atomic<float> clickDb { 0.0f };
    MultitrackPlayer multitrack;
    std::atomic<bool> learning { false };      // aprendendo um CC: todo controlador vai para a interface
    std::atomic<float> masterPeak { 0.0f };
    std::atomic<bool> patchLock { false };     // trava as trocas de patch (lista, Prev/Next, MIDI)
    std::atomic<int> midiActivity { 0 };
    std::atomic<bool> learningNote { false };   // aprende a próxima nota tocada, sem tocar o som
    std::atomic<int> learnedNote { -1 };

    // Arranjador: estilo tocado pelo acorde da mão esquerda; cada faixa vai para os canais marcados.
    style::Player arranger;
    std::atomic<bool> arrangerOn { false };
    std::atomic<int> arrangerSplit { 54 };
    template <typename F> void withArranger (F&& f) { const juce::ScopedLock sl (lock); f (arranger); }

    Patch* activePatch() const { return active.load(); }
    double sampleRate() const { return rate; }
    int blockSize() const { return maxBlock; }

    void prepare (double sampleRate, int blockSize);
    void setConcert (std::unique_ptr<Concert>);
    void activate (Patch*);
    void forget (Patch*);        // antes de destruir um patch
    void panic();
    void setMappedControllers (const std::vector<Mapping>&);

    // base de playback
    bool loadTrack (const juce::File&, bool loop);
    juce::File trackFile() const { return currentTrack; }
    juce::AudioTransportSource transport;
    std::atomic<float> trackDb { 0.0f };

    // gravação da saída geral
    bool startRecording (const juce::File&);
    void stopRecording();
    bool isRecording() const { return recording; }

    // afinador
    std::atomic<int> tunerInput { -1 };          // -1 = desligado
    std::atomic<bool> tunerMutes { true };
    void copyTunerSamples (std::vector<float>&) const;

    std::atomic<int> beatsPerBar { 4 };
    std::atomic<int> bankMsb { 0 }, bankLsb { 0 };

    // Acrescenta um slot já instanciado a um canal, preparando-o fora do lock.
    void prepareSlot (Slot&);
    void insertSlot (Strip&, int index, std::unique_ptr<Slot>);
    void removeSlot (Strip&, int index);
    std::unique_ptr<Strip> removeStrip (Patch&, int index);
    void addStrip (Patch&, std::unique_ptr<Strip>);

    void process (const float* const* input, int numIn, float* const* output, int numOut,
                  int numSamples, juce::MidiBuffer& midi);

    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override {}
    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;
    juce::Optional<PositionInfo> getPosition() const override;

private:
    enum class Mode { active, ringing, global };

    void processBlockChunk (const float* const* input, int numIn, int offset, int numSamples,
                            const juce::MidiBuffer& midi);
    float processPatch (Patch&, Mode, const float* const* input, int numIn, int offset,
                        int numSamples, const juce::MidiBuffer& midi);
    void routeMidi (Strip&, Mode, int patchTranspose, const juce::MidiBuffer& in, juce::MidiBuffer& out, bool skipRange = false);
    void runChain (Strip&, juce::AudioBuffer<float>&, int numSamples);
    float finishStrip (Strip&, juce::AudioBuffer<float>&, int numSamples, bool audible);
    static void releaseAll (Strip&, juce::MidiBuffer&);
    static int heldNotes (const Patch&);
    void flushPatch (Patch&);

    std::atomic<Patch*> active { nullptr };
    static constexpr int maxRinging = 4;
    std::array<Patch*, maxRinging> ringing {};
    std::array<std::atomic<bool>, 128> mapped {};
    std::atomic<bool> panicRequested { false };

    double rate = 44100.0;
    int maxBlock = 512;
    juce::AudioBuffer<float> mix, stripBuffer, trackBuffer, direct, clickBuffer;
    std::array<juce::AudioBuffer<float>, numAux> auxBus;

    juce::AudioFormatManager audioFormats;
    juce::TimeSliceThread diskThread { "disco" };
    std::unique_ptr<juce::AudioFormatReaderSource> trackSource;
    juce::File currentTrack;
    juce::CriticalSection recordLock;
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer;
    std::atomic<bool> recording { false };
    std::array<std::atomic<float>, tunerSize> tunerRing {};
    std::atomic<int> tunerWrite { 0 };
    juce::MidiBuffer chunkMidi, liveMidi, playedMidi;
    std::array<juce::MidiBuffer, style::numTracks> arrangerMidi;
    std::array<bool, 128> chordHeld {};

    // estado dos controladores, repassado ao patch recém-ativado
    std::array<int, 16> pedalValue {}, bendValue {}, modValue {};
    std::atomic<bool> sendControllerState { false };

    double beatPosition = 0.0, clickPhase = 0.0;
    float clickEnv = 0.0f, clickFreq = 1000.0f;
    juce::int64 samplePosition = 0;

    juce::WeakReference<Engine>::Master masterReference;
    friend class juce::WeakReference<Engine>;
};
} // namespace cl
