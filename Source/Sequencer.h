#pragma once
// Arpejador e sequenciador de bateria (piano roll). Os dois seguem o andamento do metrônomo
// (posição em tempos do motor), por isso ficam sempre em sincronia com ele e entre si.
#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

namespace cl
{
//==============================================================================
// Arpejador
//==============================================================================
struct ArpSettings
{
    std::atomic<bool> on { false }, latch { false };
    std::atomic<int> mode { 0 };        // 0 sobe, 1 desce, 2 sobe e desce, 3 desce e sobe, 4 aleatório, 5 ordem tocada, 6 acorde
    std::atomic<int> rate { 3 };        // índice em arpRates()
    std::atomic<int> octaves { 1 };     // 1 a 4
    std::atomic<int> gate { 70 };       // % da duração do passo
    std::atomic<int> swing { 0 };       // 0 a 100 %
    std::atomic<int> velocity { 0 };    // 0 = usa a intensidade tocada
};

struct ArpRate { const char* name; double beats; };
inline const std::array<ArpRate, 6>& arpRates()
{
    static const std::array<ArpRate, 6> r { { { "1/4", 1.0 }, { "1/8", 0.5 }, { "1/8 tercina", 1.0 / 3.0 },
                                              { "1/16", 0.25 }, { "1/16 tercina", 1.0 / 6.0 }, { "1/32", 0.125 } } };
    return r;
}
inline const char* const* arpModeNames()
{
    static const char* const names[] { "Sobe", "Desce", "Sobe e desce", "Desce e sobe", "Aleatório", "Ordem tocada", "Acorde", nullptr };
    return names;
}

class ArpState
{
public:
    bool busy() const { return count > 0 || soundingCount > 0; }

    void reset()
    {
        count = 0; soundingCount = 0; offBeat = -1.0; nextK = invalid; pos = 0;
        down.fill (false);
    }

    // Lê `in`, escreve em `out` (limpo antes). Com on = false apenas solta o que estiver soando e repassa tudo.
    void process (const juce::MidiBuffer& in, juce::MidiBuffer& out, int n, double beatStart, double bps, bool on,
                  const ArpSettings& set, int keyLow, int keyHigh, int velLow, int velHigh, int wantedChannel)
    {
        out.clear();
        if (! on)
        {
            for (int i = 0; i < soundingCount; ++i)
                out.addEvent (juce::MidiMessage::noteOff (sounding[(size_t) i].channel, sounding[(size_t) i].note), 0);
            reset();
            out.addEvents (in, 0, n, 0);
            return;
        }

        const bool latch = set.latch.load();
        if (! latch) dropReleased();

        const double step = arpRates()[(size_t) juce::jlimit (0, 5, set.rate.load())].beats;
        const double swing = juce::jlimit (0, 100, set.swing.load()) / 100.0 * 0.5;
        if (std::abs (step - lastStep) > 1e-9) { lastStep = step; nextK = invalid; }
        auto stepTime = [&] (juce::int64 k) { return (double) k * step + ((k & 1) != 0 ? swing * step : 0.0); };

        const double b1 = beatStart + n * bps;
        if (nextK == invalid)
            nextK = (juce::int64) std::floor (beatStart / step) - 1;
        while (stepTime (nextK) < beatStart - 1e-9) ++nextK;
        if (stepTime (nextK) > beatStart + 2.0 * step + 1.0) nextK = (juce::int64) std::floor (beatStart / step);

        auto it = in.begin();
        const auto end = in.end();
        for (;;)
        {
            const int eventAt = it != end ? (*it).samplePosition : kNone;
            int stepAt = kNone, offAt = kNone;
            if (const double t = stepTime (nextK); t < b1) stepAt = juce::jlimit (0, n - 1, (int) std::ceil ((t - beatStart) / bps));
            if (offBeat >= 0.0 && soundingCount > 0 && offBeat < b1) offAt = juce::jlimit (0, n - 1, (int) std::ceil ((offBeat - beatStart) / bps));
            const int at = juce::jmin (eventAt, stepAt, offAt);
            if (at == kNone) break;

            if (offAt == at)
            {
                releaseSounding (out, at);
                offBeat = -1.0;
            }
            else if (eventAt == at)
            {
                handle ((*it).getMessage(), at, out, set, keyLow, keyHigh, velLow, velHigh, wantedChannel);
                ++it;
            }
            else
            {
                const double t = stepTime (nextK);
                fire (out, at, set);
                offBeat = t + juce::jlimit (5, 100, set.gate.load()) / 100.0 * step;
                ++nextK;
            }
        }
    }

private:
    static constexpr int kNone = 0x7fffffff;
    static constexpr juce::int64 invalid = (juce::int64) 1 << 62;
    struct Key { int note = 0, velocity = 100, channel = 1; };
    struct Voice { int note = 0, channel = 1; };

    std::array<Key, 16> keys {};
    int count = 0;
    std::array<bool, 128> down {};
    std::array<Voice, 64> sounding {};
    int soundingCount = 0;
    double offBeat = -1.0, lastStep = 0.0;
    juce::int64 nextK = invalid;
    int pos = 0;
    juce::uint32 seed = 12345u;

    void dropReleased()
    {
        int w = 0;
        for (int i = 0; i < count; ++i)
            if (down[(size_t) keys[(size_t) i].note]) keys[(size_t) w++] = keys[(size_t) i];
        count = w;
    }

    void releaseSounding (juce::MidiBuffer& out, int at)
    {
        for (int i = 0; i < soundingCount; ++i)
            out.addEvent (juce::MidiMessage::noteOff (sounding[(size_t) i].channel, sounding[(size_t) i].note), at);
        soundingCount = 0;
    }

    void handle (const juce::MidiMessage& m, int at, juce::MidiBuffer& out, const ArpSettings& set,
                 int keyLow, int keyHigh, int velLow, int velHigh, int wanted)
    {
        const int channel = m.getChannel();
        const bool mine = channel >= 1 && (wanted == 0 || channel == wanted);
        if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            releaseSounding (out, at);
            count = 0; down.fill (false); offBeat = -1.0;
            out.addEvent (m, at);
            return;
        }
        if (! mine || (! m.isNoteOn() && ! m.isNoteOff()))
        {
            out.addEvent (m, at);
            return;
        }
        const int note = m.getNoteNumber();
        if (m.isNoteOn())
        {
            const int velocity = m.getVelocity();
            if (note < keyLow || note > keyHigh || velocity < velLow || velocity > velHigh) return;
            bool anyDown = false;
            for (int i = 0; i < 128 && ! anyDown; ++i) anyDown = down[(size_t) i];
            if (set.latch.load() && ! anyDown) count = 0;
            down[(size_t) note] = true;
            for (int i = 0; i < count; ++i)
                if (keys[(size_t) i].note == note) { keys[(size_t) i].velocity = velocity; return; }
            if (count == 0) pos = 0;
            if (count < (int) keys.size()) keys[(size_t) count++] = { note, velocity, channel };
        }
        else
        {
            down[(size_t) note] = false;
            if (! set.latch.load()) dropReleased();
        }
    }

    // Monta a sequência (nota, intensidade, canal) do modo escolhido e toca o próximo passo.
    void fire (juce::MidiBuffer& out, int at, const ArpSettings& set)
    {
        releaseSounding (out, at);
        if (count == 0) return;

        const int mode = set.mode.load();
        std::array<Key, 16> base = keys;
        if (mode != 5)
            std::sort (base.begin(), base.begin() + count, [] (const Key& a, const Key& b) { return a.note < b.note; });

        std::array<Key, 64> ext {};
        int length = 0;
        const int octaves = juce::jlimit (1, 4, set.octaves.load());
        for (int o = 0; o < octaves; ++o)
            for (int i = 0; i < count; ++i)
                if (base[(size_t) i].note + 12 * o <= 127)
                {
                    ext[(size_t) length] = base[(size_t) i];
                    ext[(size_t) length++].note += 12 * o;
                }

        const int fixed = set.velocity.load();
        auto play = [&] (const Key& k)
        {
            if (soundingCount >= (int) sounding.size()) return;
            const int v = fixed > 0 ? fixed : k.velocity;
            out.addEvent (juce::MidiMessage::noteOn (k.channel, k.note, (juce::uint8) juce::jlimit (1, 127, v)), at);
            sounding[(size_t) soundingCount++] = { k.note, k.channel };
        };

        if (mode == 6)
        {
            for (int i = 0; i < length; ++i) play (ext[(size_t) i]);
            return;
        }

        std::array<Key, 130> seq {};
        int total = 0;
        auto add = [&] (const Key& k) { if (total < (int) seq.size()) seq[(size_t) total++] = k; };
        switch (mode)
        {
            case 1: for (int i = length - 1; i >= 0; --i) add (ext[(size_t) i]); break;
            case 2:
                for (int i = 0; i < length; ++i) add (ext[(size_t) i]);
                for (int i = length - 2; i >= 1; --i) add (ext[(size_t) i]);
                break;
            case 3:
                for (int i = length - 1; i >= 0; --i) add (ext[(size_t) i]);
                for (int i = 1; i <= length - 2; ++i) add (ext[(size_t) i]);
                break;
            default: for (int i = 0; i < length; ++i) add (ext[(size_t) i]); break;
        }
        if (total == 0) return;
        int index;
        if (mode == 4)
        {
            seed = seed * 1664525u + 1013904223u;
            index = (int) ((seed >> 8) % (juce::uint32) total);
        }
        else
            index = pos++ % total;
        play (seq[(size_t) index]);
    }
};

//==============================================================================
// Sequenciador de bateria (piano roll)
//==============================================================================
constexpr int seqPpq = 480;      // resolução das posições guardadas (ticks por tempo)

struct DrumHit
{
    int tick = 0, note = 36, velocity = 100;
    int length = 0;          // ticks; 0 = golpe curto (bateria)
    int chance = 100;        // % de chance de tocar a cada volta
    double notBefore = 0.0;  // só em nota recém-gravada: não repetir na mesma passada (não é salvo)
    int epoch = -1, scene = 0;   // scene: cena em que foi gravada (não é salvo)
    bool operator== (const DrumHit& o) const { return tick == o.tick && note == o.note; }
};

constexpr int maxScenes = 8;

// Cada canal guarda um trecho (clip) por cena. Só o da cena atual toca; a troca acontece na linha do compasso.
class DrumSequencer
{
public:
    DrumSequencer() { stored.fill (2); }

    std::atomic<bool> running { false };
    std::atomic<bool> noteMode { false };       // tela: false = peças de bateria, true = notas com duração
    std::atomic<int> bars { 2 }, beatsPerBar { 4 };     // bars = tamanho do trecho atual
    std::atomic<bool> recording { false };      // gravando o que se toca
    std::atomic<bool> muted { false }, solo { false };
    std::atomic<bool> restart { false }, countIn { false };   // entrar de novo no próximo compasso / com um de contagem
    std::atomic<int> quantize { seqPpq / 4 };   // ticks; 0 = sem quantizar
    std::atomic<int> revision { 0 };            // muda quando a gravação acrescenta notas
    std::atomic<float> playBeat { -1.0f };      // posição dentro do padrão, em tempos (para a tela); -1 = parado
    std::atomic<int> scene { 0 }, queued { -1 };    // cena que toca e cena esperando o próximo compasso

    // Edição (thread de mensagens). O áudio só lê com tryLock. Sem número, vale a cena atual.
    template <typename F> void edit (F&& f) { const juce::SpinLock::ScopedLockType sl (lock); f (clips[index (scene)]); }
    template <typename F> void editScene (int s, F&& f) { const juce::SpinLock::ScopedLockType sl (lock); f (clips[index (s)]); }
    std::vector<DrumHit> copy (int s = -1) const { const juce::SpinLock::ScopedLockType sl (lock); return clips[index (s < 0 ? scene.load() : s)]; }
    bool empty (int s = -1) const { const juce::SpinLock::ScopedLockType sl (lock); return clips[index (s < 0 ? scene.load() : s)].empty(); }
    int barsOf (int s) const { const juce::SpinLock::ScopedLockType sl (lock); return s == scene.load() ? bars.load() : stored[index (s)]; }
    void setBars (int s, int value)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        if (s == scene.load()) bars = value; else stored[index (s)] = value;
    }
    double lengthBeats() const { return (double) bars.load() * beatsPerBar.load(); }
    bool active() const { return wasRunning || pendingCount > 0; }

    // Troca de cena imediata (parado, ao abrir o concerto).
    void setScene (int s)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        switchTo (index (s));
    }
    // Dispara a cena: tocando, entra no próximo compasso; parado, começa se o trecho tiver notas.
    void launch (int s)
    {
        if (running.load()) { queued = (int) index (s); return; }
        setScene (s);
        if (! empty()) { countIn = false; restart = true; running = true; }
    }
    void copyScene (int from, int to)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        if (index (from) == index (to)) return;
        clips[index (to)] = clips[index (from)];
        const int length = from == scene.load() ? bars.load() : stored[index (from)];
        if (to == scene.load()) bars = length; else stored[index (to)] = length;
    }
    void removeScene (int s)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        const int current = scene.load();
        stored[index (current)] = bars.load();
        for (int i = (int) index (s); i + 1 < maxScenes; ++i)
        {
            clips[(size_t) i] = std::move (clips[(size_t) i + 1]);
            stored[(size_t) i] = stored[(size_t) i + 1];
        }
        clips.back().clear();
        const int next = current > s ? current - 1 : current;
        scene = next;
        bars = stored[index (next)];
        queued = -1;
        ++revision;
    }

    // Gera as notas do bloco em `out` (canal `channel`). Começa no próximo compasso do metrônomo
    // ou, com a música do Mixer tocando (`song`), no próximo compasso da música.
    void process (juce::MidiBuffer& out, int n, double beatStart, double bps, int channel, bool song = false,
                  bool play = true, bool silent = false)
    {
        const double b1 = beatStart + n * bps;
        if (! running.load() || ! play)
        {
            if (! running.load()) { recording = false; queued = -1; }
            if (wasRunning)
            {
                for (int i = 0; i < pendingCount; ++i)
                    out.addEvent (juce::MidiMessage::noteOff (pending[(size_t) i].channel, pending[(size_t) i].note), 0);
                pendingCount = 0;
                wasRunning = false;
                playBeat = -1.0f;
            }
            return;
        }
        const double perBar = (double) juce::jmax (1, beatsPerBar.load());
        // a música pulou (voltar ao início, tocar de novo) ou a referência de tempo mudou: entra de novo num compasso
        if (restart.exchange (false) || (wasRunning && (song != inSong || std::abs (beatStart - expectedStart) > 0.75)))
        {
            for (int i = 0; i < pendingCount; ++i)
                out.addEvent (juce::MidiMessage::noteOff (pending[(size_t) i].channel, pending[(size_t) i].note), 0);
            pendingCount = 0;
            wasRunning = false;
        }
        inSong = song;
        expectedStart = b1;
        if (! wasRunning)
        {
            startBeat = std::ceil (beatStart / perBar - 1e-9) * perBar + (countIn.exchange (false) ? perBar : 0.0);
            wasRunning = true;
            ++epoch;
        }

        // notas que terminam neste bloco
        for (int i = 0; i < pendingCount;)
        {
            if (pending[(size_t) i].offBeat < b1)
            {
                const int at = juce::jlimit (0, n - 1, (int) std::ceil ((pending[(size_t) i].offBeat - beatStart) / bps));
                out.addEvent (juce::MidiMessage::noteOff (pending[(size_t) i].channel, pending[(size_t) i].note), at);
                pending[(size_t) i] = pending[(size_t) --pendingCount];
            }
            else ++i;
        }

        const juce::SpinLock::ScopedTryLockType sl (lock);
        if (! sl.isLocked()) return;
        const auto emit = [&] (double fromBeat, double toBeat)
        {
            const double length = juce::jmax (1.0, lengthBeats());
            const double from = juce::jmax (0.0, fromBeat - startBeat), to = toBeat - startBeat;
            if (to <= from) return;
            for (auto cycle = (juce::int64) std::floor (from / length); cycle <= (juce::int64) std::floor (to / length); ++cycle)
                for (const auto& hit : clips[index (scene)])
                {
                    const double t = (double) cycle * length + (double) hit.tick / seqPpq;
                    if (t < from || t >= to || hit.tick >= (int) (length * seqPpq) || silent) continue;
                    if (hit.epoch == epoch && startBeat + t <= hit.notBefore) continue;
                    if (hit.chance < 100 && (int) (random() % 100u) >= hit.chance) continue;
                    const int at = juce::jlimit (0, n - 1, (int) std::ceil ((startBeat + t - beatStart) / bps));
                    for (int i = 0; i < pendingCount; ++i)      // mesma nota ainda soando: solta antes
                        if (pending[(size_t) i].note == hit.note)
                        {
                            out.addEvent (juce::MidiMessage::noteOff (pending[(size_t) i].channel, hit.note), at);
                            pending[(size_t) i] = pending[(size_t) --pendingCount];
                            break;
                        }
                    out.addEvent (juce::MidiMessage::noteOn (channel, hit.note, (juce::uint8) juce::jlimit (1, 127, hit.velocity)), at);
                    if (pendingCount < (int) pending.size())
                        pending[(size_t) pendingCount++] = { hit.note, channel, startBeat + t + (hit.length > 0 ? juce::jmax (0.02, (double) hit.length / seqPpq) : 0.125) };
                }
        };

        const double nextBar = std::ceil (beatStart / perBar - 1e-9) * perBar;
        if (queued.load() >= 0 && nextBar < b1)     // a cena nova entra exatamente na linha do compasso
        {
            emit (beatStart, nextBar);
            switchTo (index (queued.load()));
            startBeat = juce::jmax (startBeat, nextBar);
            ++epoch;
            emit (nextBar, b1);
        }
        else
            emit (beatStart, b1);

        const double rel = beatStart - startBeat;
        playBeat = rel < 0.0 ? -1.0f : (float) std::fmod (rel, juce::jmax (1.0, lengthBeats()));
    }

    // Gravação (thread de áudio, depois de process()): as notas tocadas viram notas do padrão ao soltar a tecla.
    // Mesmo sem gravar, o que se toca fica guardado para o "Resgatar".
    void capture (const juce::MidiBuffer& in, int n, double beatStart, double bps, int shift,
                  int keyLow, int keyHigh, int velLow, int velHigh, int channel)
    {
        const bool writing = recording.load() && running.load() && wasRunning;
        if (! writing)
            for (int i = 0; i < 128 && openCount > 0; ++i)
                if (open[(size_t) i].down) finish (i, beatStart);
        for (const auto meta : in)
        {
            const auto m = meta.getMessage();
            if (! m.isNoteOn() && ! m.isNoteOff()) continue;
            if (channel != 0 && m.getChannel() != channel) continue;
            const int note = m.getNoteNumber(), stored_ = note + shift;
            const double at = beatStart + juce::jlimit (0, n - 1, meta.samplePosition) * bps;
            const bool accepted = note >= keyLow && note <= keyHigh && stored_ >= 0 && stored_ <= 127
                                  && (m.isNoteOff() || (m.getVelocity() >= velLow && m.getVelocity() <= velHigh));
            if (accepted)
            {
                const auto scope = playedFifo.write (1);
                scope.forEach ([this, &m, stored_, at] (int i) { played[(size_t) i] = { at, stored_, m.isNoteOn() ? m.getVelocity() : 0 }; });
            }
            if (! writing) continue;
            auto& o = open[(size_t) note];
            if (o.down) finish (note, at);
            // um pouco antes do "1" ainda vale como o "1"
            if (! m.isNoteOn() || ! accepted || at - startBeat < -0.25) continue;
            o = { true, at, m.getVelocity(), stored_ };
            ++openCount;
        }
    }
    bool hasOpen() const { return openCount > 0; }

    // Thread de mensagens: passa as notas gravadas para o padrão.
    bool drain()
    {
        if (const int ready = playedFifo.getNumReady(); ready > 0)
        {
            const auto scope = playedFifo.read (ready);
            scope.forEach ([this] (int i)
            {
                const auto& p = played[(size_t) i];
                if (! history.empty() && p.beat < history.back().beat - 1.0) history.clear();   // o tempo voltou
                history.push_back (p);
            });
            if (history.size() > 1024) history.erase (history.begin(), history.end() - 1024);
        }
        const int ready = fifo.getNumReady();
        if (ready == 0) return false;
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            const auto scope = fifo.read (ready);
            scope.forEach ([this] (int i)
            {
                const auto& h = queue[(size_t) i];
                auto& hits = clips[index (h.scene)];
                hits.erase (std::remove (hits.begin(), hits.end(), h), hits.end());
                hits.push_back (h);
            });
        }
        ++revision;
        return true;
    }

    // Thread de mensagens: a última frase tocada (sem pausa maior que um compasso) vira o trecho atual,
    // no tempo em que foi tocada. Devolve quantas notas entraram.
    int rescue()
    {
        drain();
        struct Note { double on, off; int note, velocity; };
        std::vector<Note> notes;
        for (const auto& p : history)
        {
            if (p.velocity > 0) { notes.push_back ({ p.beat, -1.0, p.note, p.velocity }); continue; }
            for (auto it = notes.rbegin(); it != notes.rend(); ++it)
                if (it->note == p.note && it->off < 0.0) { it->off = p.beat; break; }
        }
        if (notes.empty()) return 0;
        for (auto& note : notes)
            if (note.off < 0.0) note.off = note.on + 0.5;
        const double perBar = (double) juce::jmax (1, beatsPerBar.load());
        size_t first = notes.size() - 1;
        while (first > 0 && notes[first].on - notes[first - 1].off <= perBar) --first;
        double origin = std::floor ((notes[first].on + 0.25) / perBar) * perBar;
        const int needed = (int) std::floor ((notes.back().on - origin) / perBar + 1e-6) + 1;
        int length = 1;
        while (length < needed && length < 16) length *= 2;
        if (needed > length) origin += (needed - length) * perBar;     // longa demais: ficam os últimos compassos
        const int total = (int) (length * perBar) * seqPpq;
        std::vector<DrumHit> hits;
        for (size_t i = first; i < notes.size(); ++i)
        {
            const auto& note = notes[i];
            if (note.on < origin - 0.25) continue;
            const int tick = juce::jlimit (0, total - 1, juce::roundToInt ((note.on - origin) * seqPpq));
            const int held = noteMode.load() ? juce::jlimit (30, total, juce::roundToInt ((note.off - note.on) * seqPpq)) : 0;
            DrumHit hit { tick, note.note, note.velocity, held };
            hits.erase (std::remove (hits.begin(), hits.end(), hit), hits.end());
            hits.push_back (hit);
        }
        if (hits.empty()) return 0;
        const int count = (int) hits.size();
        setBars (scene.load(), length);
        edit ([&hits] (std::vector<DrumHit>& h) { h = std::move (hits); });
        history.clear();
        ++revision;
        return count;
    }

private:
    struct Pending { int note = 0, channel = 1; double offBeat = 0.0; };
    struct Played { double beat = 0.0; int note = 60, velocity = 0; };

    static size_t index (int s) { return (size_t) juce::jlimit (0, maxScenes - 1, s); }
    void switchTo (size_t next)     // com o lock na mão
    {
        stored[index (scene)] = bars.load();
        scene = (int) next;
        bars = stored[next];
        queued = -1;
    }
    juce::uint32 random()
    {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 8;
    }

    mutable juce::SpinLock lock;
    std::array<std::vector<DrumHit>, maxScenes> clips;
    std::array<int, maxScenes> stored {};
    std::array<Pending, 128> pending {};
    int pendingCount = 0;
    struct Open { bool down = false; double beat = 0.0; int velocity = 100, note = 60; };
    std::array<Open, 128> open {};
    int openCount = 0, epoch = 0;
    juce::uint32 seed = 777u;
    juce::AbstractFifo fifo { 512 }, playedFifo { 512 };
    std::array<DrumHit, 512> queue {};
    std::array<Played, 512> played {};
    std::vector<Played> history;      // só a thread de mensagens
    bool wasRunning = false, inSong = false;

    void finish (int key, double offBeat)
    {
        auto& o = open[(size_t) key];
        o.down = false;
        --openCount;
        const double total = juce::jmax (1.0, lengthBeats()) * seqPpq;
        const int q = quantize.load();
        const double rel = juce::jmax (0.0, (o.beat - startBeat) * seqPpq);
        const auto tick = q > 0 ? (juce::int64) std::llround (rel / q) * q : (juce::int64) std::llround (rel);
        int length = 0;
        if (noteMode.load())
        {
            const double held = (offBeat - o.beat) * seqPpq;
            length = q > 0 ? juce::jmax (1, juce::roundToInt (held / q)) * q : juce::jmax (30, juce::roundToInt (held));
            length = juce::jmin (length, (int) total);
        }
        DrumHit hit { (int) (tick % (juce::int64) total), o.note, o.velocity, length };
        hit.notBefore = startBeat + (double) tick / seqPpq + 0.001;
        hit.epoch = epoch;
        hit.scene = scene.load();
        const auto scope = fifo.write (1);
        scope.forEach ([this, &hit] (int index) { queue[(size_t) index] = hit; });
    }
    double startBeat = 0.0, expectedStart = 0.0;
};

// Modelos de partida para o piano roll (16 passos por compasso de 4 tempos; notas General MIDI).
struct DrumTemplate { const char* name; const char* steps; };   // "nota:passo,passo,…;nota:…"
inline const std::array<DrumTemplate, 6>& drumTemplates()
{
    static const std::array<DrumTemplate, 6> t { {
        { "Rock 8", "36:0,8,10;38:4,12;42:0,2,4,6,8,10,12,14" },
        { "Pop 16", "36:0,7,8;38:4,12;42:0,2,4,6,8,10,12,14;46:15" },
        { "Disco", "36:0,4,8,12;38:4,12;42:2,6,10,14;46:2,6,10,14" },
        { "Funk", "36:0,3,6,10;38:4,12,15;42:0,2,4,6,8,10,12,14" },
        { "Bossa nova", "36:0,6,8,14;37:0,3,6,10,13;42:0,2,4,6,8,10,12,14" },
        { "Balada", "36:0,10;38:4,12;42:0,2,4,6,8,10,12,14" } } };
    return t;
}

inline void applyTemplate (std::vector<DrumHit>& hits, const char* spec, int bars)
{
    hits.clear();
    for (auto& lane : juce::StringArray::fromTokens (juce::String (spec), ";", {}))
    {
        const int note = lane.upToFirstOccurrenceOf (":", false, false).getIntValue();
        for (auto& s : juce::StringArray::fromTokens (lane.fromFirstOccurrenceOf (":", false, false), ",", {}))
            for (int bar = 0; bar < bars; ++bar)
                hits.push_back ({ (bar * 16 + s.getIntValue()) * (seqPpq / 4), note, (note == 42 || note == 46) && s.getIntValue() % 4 != 0 ? 70 : 100 });
    }
}
} // namespace cl
