#pragma once
// Estilos de teclado arranjador (Yamaha SFF1/SFF2: .sty, .prs, .sst…). O estilo é um arquivo
// MIDI com marcadores de parte (Intro A, Main A, Fill In AA, Ending A…) e um bloco CASM, que diz
// como cada canal é transposto pelo acorde tocado. Aqui só se lê o que é preciso para tocar:
// notas, partes e regras de transposição. Timbres e volumes do arquivo são ignorados.
#include "Common.h"

namespace cl::style
{
constexpr int numTracks = 8;      // canais de destino 9–16: ritmo 2, ritmo 1, baixo, acordes 1–2, pad, frases 1–2

inline const char* trackName (int track)
{
    static const char* const names[] { "Ritmo 2", "Bateria", "Baixo", "Acorde 1", "Acorde 2", "Pad", "Frase 1", "Frase 2" };
    return names[juce::jlimit (0, numTracks - 1, track)];
}

// Regra de transposição de um canal de origem (CASM).
struct Rule
{
    int track = 0;             // 0–7: canal de destino menos 9
    bool rootFixed = false;    // true: a nota fica perto da original; false: sobe/desce pela fundamental
    int type = 0;              // NTT: 0 sem mudança por tipo de acorde
    int highKey = 7;           // fundamentais acima disto descem uma oitava
    int low = 0, high = 127;   // limites de nota depois de transpor
    bool rhythm = false;       // bateria e percussão: nunca transpõe
};

struct Note
{
    int start = 0, length = 0;   // em ticks, relativo ao início da parte
    int source = 0;              // canal de origem 0–15
    int note = 60, velocity = 100;
};

struct Section
{
    juce::String name;
    int length = 0;              // ticks
    int beats = 4, unit = 4;     // fórmula de compasso
    std::vector<Note> notes;     // ordenadas por início
    std::array<Rule, 16> rules;  // por canal de origem
    std::array<bool, 16> used {};   // canal de origem com regra explícita ou notas
    int barTicks (int ppq) const { return juce::jmax (1, ppq * 4 * beats / juce::jmax (1, unit)); }
};

struct Style
{
    juce::String name;
    int ppq = 480;
    double tempo = 120.0;
    std::vector<Section> sections;

    const Section* find (const juce::String& n) const
    {
        for (auto& s : sections)
            if (s.name.equalsIgnoreCase (n)) return &s;
        return nullptr;
    }
    int indexOf (const juce::String& n) const
    {
        for (int i = 0; i < (int) sections.size(); ++i)
            if (sections[(size_t) i].name.equalsIgnoreCase (n)) return i;
        return -1;
    }
};

// Lê o conteúdo do arquivo. Devolve nulo e preenche `error` se não for um estilo legível.
std::shared_ptr<Style> parse (const void* data, size_t size, juce::String& error);
std::shared_ptr<Style> load (const juce::File&, juce::String& error);

//==============================================================================
// Acorde reconhecido na mão esquerda.
enum class ChordType { major, minor, dom7, major7, minor7, dim, aug, sus4, sus2, minor7b5, dim7, six, minor6, count };

struct Chord
{
    int root = 0;                         // 0 = Dó … 11 = Si
    ChordType type = ChordType::major;
    bool operator== (const Chord& o) const { return root == o.root && type == o.type; }
};

juce::String chordName (const Chord&);

// Reconhece o acorde pelas notas seguradas (uma nota sozinha vale acorde maior).
// Devolve falso se não houver notas.
bool recognise (const std::array<bool, 128>& held, Chord& out);

// Nota transposta para o acorde `chord`, segundo a regra. A nota de origem está em Dó maior.
int transpose (int note, const Chord& chord, const Rule& rule);

//==============================================================================
// Tocador: avança no tempo do áudio e gera as notas de cada faixa. Só a thread de áudio chama
// `process`; os comandos da interface chamam o resto sob o lock do motor.
class Player
{
public:
    enum class State { stopped, waiting, running };

    void setStyle (std::shared_ptr<const Style>);
    std::shared_ptr<const Style> style() const { return current; }

    void start (bool syncStart);            // começa na parte principal escolhida
    void startIntro (int variation);        // 0 = A, 1 = B, 2 = C
    void stop();
    void requestMain (int variation);       // 0–3 = A–D; entra pelo fill no próximo compasso
    void requestFill();                     // fill da parte principal atual
    void requestEnding (int variation);
    void setChord (const Chord&);
    void chordPressed();                    // primeira tecla do acorde com Sync Start

    State state() const { return runState.load(); }
    bool running() const { return runState.load() == State::running; }
    int mainVariation() const { return main.load(); }
    juce::String sectionName() const;
    Chord chord() const { return chord_; }

    // Gera os eventos do bloco em `out[track]`, com canal 1. `ppqRate` = ticks por amostra.
    void process (std::array<juce::MidiBuffer, numTracks>& out, int numSamples, double sampleRate, double bpm);
    void releaseAll (std::array<juce::MidiBuffer, numTracks>& out);

    std::atomic<int> sectionIndexForDisplay { -1 };

private:
    struct Playing { int track, note, original, source, end, velocity; };

    void enter (int section, std::array<juce::MidiBuffer, numTracks>& out, int at);
    void closeNotes (std::array<juce::MidiBuffer, numTracks>& out, int at, bool onlyChordTracks);
    void emitNote (const Section&, const Note&, std::array<juce::MidiBuffer, numTracks>& out, int at, int startTick);
    void retrigger (std::array<juce::MidiBuffer, numTracks>& out, int at);

    std::shared_ptr<const Style> current;
    std::atomic<State> runState { State::stopped };
    std::atomic<int> section { -1 }, main { 0 };
    int enterRequest = -1;
    bool stopRequested = false;
    double position = 0.0;                // ticks dentro da parte
    int nextSection = -1;                 // depois de um fill ou intro
    int switchAt = -1;                    // tick em que o fill pedido começa
    int switchTo = -1, afterSwitch = -1;
    bool stopAfter = false;
    bool chordDirty = false;
    Chord chord_;
    std::vector<Playing> playing;
};
} // namespace cl::style
