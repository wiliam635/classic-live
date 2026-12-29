#pragma once
// Modo VS: músicas com várias faixas tocadas em sincronia, cada uma com sua saída.
#include "Eq.h"
#include <functional>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_graphics/juce_graphics.h>

namespace cl
{
constexpr int maxOutputs = 32;

// Destino de áudio: -1 = mixagem principal; senão saída física (mono ou par estéreo).
namespace route
{
    constexpr int main = -1;
    constexpr int left = -2, right = -3;   // só um lado do Master (em mono)
    inline int mono (int channel)   { return channel * 2; }
    inline int stereo (int channel) { return channel * 2 + 1; }
    inline int channel (int r)      { return r / 2; }
    inline bool isStereo (int r)    { return (r & 1) != 0; }

    inline juce::String name (int r)
    {
        if (r == left)  return juce::String::fromUTF8 ("L (esquerda)");
        if (r == right) return juce::String::fromUTF8 ("R (direita)");
        if (r < 0) return juce::String::fromUTF8 ("Master");
        const int c = channel (r) + 1;
        return isStereo (r) ? juce::String::fromUTF8 ("Saídas ") + juce::String (c) + "-" + juce::String (c + 1)
                            : juce::String::fromUTF8 ("Saída ") + juce::String (c);
    }

    // Soma um sinal estéreo no destino. Saída que não existe fica muda (nunca vai para o P.A.).
    inline void add (int r, const float* inL, const float* inR, int n, float gain,
                     juce::AudioBuffer<float>& mix, juce::AudioBuffer<float>& direct)
    {
        if (r == left || r == right)
        {
            const int side = r == left ? 0 : 1;
            mix.addFrom (side, 0, inL, n, gain * 0.5f);
            mix.addFrom (side, 0, inR, n, gain * 0.5f);
            return;
        }
        if (r < 0)
        {
            mix.addFrom (0, 0, inL, n, gain);
            mix.addFrom (1, 0, inR, n, gain);
            return;
        }
        const int c = channel (r);
        if (c >= direct.getNumChannels()) return;
        if (isStereo (r))
        {
            direct.addFrom (c, 0, inL, n, gain);
            if (c + 1 < direct.getNumChannels()) direct.addFrom (c + 1, 0, inR, n, gain);
        }
        else
        {
            direct.addFrom (c, 0, inL, n, gain * 0.5f);
            direct.addFrom (c, 0, inR, n, gain * 0.5f);
        }
    }
}

// Trecho em segundos.
struct Region
{
    double start = 0.0, end = 0.0;
};

// Bloco de uma faixa: o trecho [start, end) do arquivo tocado a partir de `at` na música.
struct Clip
{
    double at = 0.0, start = 0.0, end = 0.0;
    double length() const { return end - start; }
    double finish() const { return at + end - start; }
};

// Parte do bloco que cai em [from, to), deslocada de `shift`.
inline void keepClip (std::vector<Clip>& out, const Clip& c, double from, double to, double shift)
{
    const double a = juce::jmax (from, c.at), b = juce::jmin (to, c.finish());
    if (b - a > 0.01) out.push_back ({ a + shift, c.start + a - c.at, c.start + b - c.at });
}

struct TrackInfo
{
    juce::String name, file;
    std::atomic<float> gainDb { 0.0f }, peak { 0.0f }, peakRight { 0.0f };
    std::atomic<bool> mute { false }, solo { false };
    std::atomic<int> output { route::main };
    Eq eq;
    bool click = false;          // faixa de click gerada pelo programa
    std::vector<Region> silences; // trechos calados, no tempo da música editada
    bool ownClips = false;        // blocos próprios (cortados ou arrastados); senão segue a música
    std::vector<Clip> clips;      // em ordem, sem sobreposição
};

// Início de uma parte da música (Intro, Verso, Refrão…). Vale até a próxima marcação.
struct Marker
{
    double time = 0.0;      // segundos
    juce::String name;
};

struct Song
{
    juce::String name { "Nova música" };
    std::vector<std::unique_ptr<TrackInfo>> tracks;
    std::vector<double> beats;   // segundos de cada batida; vazio = ainda não detectadas
    int accentShift = 0;         // (batida + accentShift) % tempos == 0 é o primeiro tempo
    std::vector<Marker> markers; // em ordem de tempo; só a interface usa

    // Edição sem mexer nos arquivos: a música é uma sequência de pedaços deles.
    // Vazio = os arquivos inteiros. `beats` continua no tempo dos arquivos;
    // marcações e silêncios ficam no tempo da música editada.
    std::vector<Region> arrangement;
    double sourceLength = 0.0;   // duração do maior arquivo (preenchida ao carregar)

    std::vector<Region> parts() const
    {
        if (! arrangement.empty()) return arrangement;
        return { { 0.0, sourceLength } };
    }

    double length() const
    {
        double longest = baseLength();
        for (auto& t : tracks)
            if (t->ownClips)
                for (auto& c : t->clips) longest = juce::jmax (longest, c.finish());
        return longest;
    }

    // duração sem contar blocos arrastados para além do fim
    double baseLength() const
    {
        double total = 0.0;
        for (auto& p : parts()) total += p.end - p.start;
        return total;
    }

    // Pedaços dos arquivos que formam o trecho [from, to) da música.
    std::vector<Region> slice (double from, double to) const
    {
        std::vector<Region> out;
        double offset = 0.0;
        for (auto& p : parts())
        {
            const double span = p.end - p.start;
            const double a = juce::jmax (from, offset), b = juce::jmin (to, offset + span);
            if (b - a > 1.0e-6) out.push_back ({ p.start + a - offset, p.start + b - offset });
            offset += span;
        }
        return out;
    }

    // ---- blocos de uma faixa ----
    std::vector<Clip> clipsOf (const TrackInfo& t) const
    {
        if (t.ownClips) return t.clips;
        std::vector<Clip> out;
        double offset = 0.0;
        for (auto& p : parts())
        {
            out.push_back ({ offset, p.start, p.end });
            offset += p.end - p.start;
        }
        return out;
    }

    int clipAt (const TrackInfo& t, double seconds) const
    {
        const auto list = clipsOf (t);
        for (int i = 0; i < (int) list.size(); ++i)
            if (seconds >= list[(size_t) i].at && seconds < list[(size_t) i].finish()) return i;
        return -1;
    }

    static void setClips (TrackInfo& t, std::vector<Clip> list)
    {
        std::sort (list.begin(), list.end(), [] (const Clip& a, const Clip& b) { return a.at < b.at; });
        t.clips = std::move (list);
        t.ownClips = true;
    }

    // Tesoura: divide em dois o bloco que passa por `seconds`.
    bool splitClip (TrackInfo& t, double seconds) const
    {
        auto list = clipsOf (t);
        const int i = clipAt (t, seconds);
        if (i < 0) return false;
        const auto c = list[(size_t) i];
        if (seconds - c.at < 0.05 || c.finish() - seconds < 0.05) return false;
        list.erase (list.begin() + i);
        keepClip (list, c, c.at, seconds, 0.0);
        keepClip (list, c, seconds, c.finish(), 0.0);
        setClips (t, list);
        return true;
    }

    bool removeClip (TrackInfo& t, int index) const
    {
        auto list = clipsOf (t);
        if (! juce::isPositiveAndBelow (index, (int) list.size())) return false;
        list.erase (list.begin() + index);
        setClips (t, list);
        return true;
    }

    // Arrasta um bloco; o que estiver embaixo dele no novo lugar é substituído.
    bool moveClip (TrackInfo& t, int index, double newAt) const
    {
        auto list = clipsOf (t);
        if (! juce::isPositiveAndBelow (index, (int) list.size())) return false;
        auto moved = list[(size_t) index];
        newAt = juce::jlimit (0.0, 3600.0 - moved.length(), newAt);
        if (std::abs (newAt - moved.at) < 0.01) return false;
        list.erase (list.begin() + index);
        moved.at = newAt;
        std::vector<Clip> out { moved };
        for (auto& c : list)
        {
            keepClip (out, c, 0.0, moved.at, 0.0);
            keepClip (out, c, moved.finish(), 1.0e9, 0.0);
        }
        setClips (t, out);
        return true;
    }

    std::vector<double> timelineBeats() const
    {
        if (arrangement.empty()) return beats;
        std::vector<double> out;
        double offset = 0.0;
        for (auto& p : arrangement)
        {
            for (auto it = std::lower_bound (beats.begin(), beats.end(), p.start - 0.02); it != beats.end() && *it < p.end - 0.02; ++it)
                out.push_back (juce::jmax (0.0, offset + *it - p.start));
            offset += p.end - p.start;
        }
        return out;
    }

    // Tira o trecho [from, to) da música inteira.
    bool cut (double from, double to)
    {
        const double total = length();
        from = juce::jlimit (0.0, total, from);
        to = juce::jlimit (from, total, to);
        const double span = to - from;
        if (span < 0.05 || total - span < 0.5) return false;
        auto next = slice (0.0, from);
        for (auto& r : slice (to, total)) next.push_back (r);

        // a parte que sobra depois do corte mantém o nome, mesmo que ele começasse no trecho tirado
        const int after = sectionAt (to);
        const juce::String carried = after >= 0 && markers[(size_t) after].time >= from - 0.02
                                         ? markers[(size_t) after].name : juce::String();
        std::vector<Marker> kept;
        for (auto& m : markers)
        {
            if (m.time < from - 0.02) kept.push_back (m);
            else if (m.time >= to - 0.02) kept.push_back ({ m.time - span, m.name });
        }
        const bool named = std::any_of (kept.begin(), kept.end(), [from] (const Marker& m) { return std::abs (m.time - from) < 0.05; });
        if (carried.isNotEmpty() && ! named && to < total - 0.05) kept.push_back ({ from, carried });
        markers = kept;
        sortMarkers();

        for (auto& t : tracks)
        {
            if (t->ownClips)
            {
                std::vector<Clip> list;
                for (auto& c : t->clips)
                {
                    keepClip (list, c, 0.0, from, 0.0);
                    keepClip (list, c, to, 1.0e9, -span);
                }
                setClips (*t, list);
            }
            std::vector<Region> silent;
            for (auto& r : t->silences)
            {
                const double a = r.start < from ? r.start : juce::jmax (from, r.start - span);
                const double b = r.end < from ? r.end : juce::jmax (from, r.end - span);
                if (b - a > 0.01) silent.push_back ({ a, b });
            }
            t->silences = silent;
        }
        setArrangement (next);
        return true;
    }

    // Toca o trecho [from, to) mais uma vez, logo depois dele.
    bool repeat (double from, double to)
    {
        const double total = length();
        from = juce::jlimit (0.0, total, from);
        to = juce::jlimit (from, total, to);
        const double span = to - from;
        if (span < 0.05 || total + span > 3600.0) return false;
        auto next = slice (0.0, to);
        for (auto& r : slice (from, total)) next.push_back (r);

        std::vector<Marker> out;
        for (auto& m : markers)
        {
            if (m.time < to - 0.02) out.push_back (m);
            else out.push_back ({ m.time + span, m.name });
            if (m.time >= from - 0.02 && m.time < to - 0.02) out.push_back ({ m.time + span, m.name });
        }
        markers = out;
        sortMarkers();

        for (auto& t : tracks)
        {
            if (t->ownClips)
            {
                std::vector<Clip> list;
                for (auto& c : t->clips)
                {
                    keepClip (list, c, 0.0, to, 0.0);
                    keepClip (list, c, to, 1.0e9, span);
                    keepClip (list, c, from, to, span);
                }
                setClips (*t, list);
            }
            std::vector<Region> silent;
            for (auto& r : t->silences)
            {
                if (r.start < to) silent.push_back ({ r.start, juce::jmin (r.end, to) });
                if (r.end > to) silent.push_back ({ r.start >= to ? r.start + span : to + span, r.end + span });
                const double a = juce::jmax (r.start, from), b = juce::jmin (r.end, to);
                if (b - a > 0.01) silent.push_back ({ a + span, b + span });
            }
            t->silences = silent;
        }
        setArrangement (next);
        return true;
    }

    static void silence (TrackInfo& track, double from, double to)
    {
        unsilence (track, from, to);
        track.silences.push_back ({ from, to });
    }

    static void unsilence (TrackInfo& track, double from, double to)
    {
        std::vector<Region> out;
        for (auto& r : track.silences)
        {
            if (r.start < from) out.push_back ({ r.start, juce::jmin (r.end, from) });
            if (r.end > to) out.push_back ({ juce::jmax (r.start, to), r.end });
        }
        track.silences = out;
    }

    // Junta pedaços que continuam um no outro; a música inteira volta a ser "sem edição".
    void setArrangement (const std::vector<Region>& next)
    {
        arrangement.clear();
        for (auto& r : next)
        {
            if (! arrangement.empty() && std::abs (arrangement.back().end - r.start) < 0.001) arrangement.back().end = r.end;
            else arrangement.push_back (r);
        }
        if (arrangement.size() == 1 && arrangement[0].start < 0.001 && std::abs (arrangement[0].end - sourceLength) < 0.001)
            arrangement.clear();
    }

    // Parte que está tocando em `seconds`; -1 antes da primeira marcação.
    int sectionAt (double seconds) const
    {
        int found = -1;
        for (int i = 0; i < (int) markers.size(); ++i)
            if (markers[(size_t) i].time <= seconds + 0.03) found = i;
        return found;
    }

    void sortMarkers()
    {
        std::stable_sort (markers.begin(), markers.end(), [] (const Marker& a, const Marker& b) { return a.time < b.time; });
    }

    // Começo de compasso mais perto de `seconds` (ou o próprio instante, sem batidas).
    double nearestBar (double seconds, int beatsPerBar) const
    {
        double best = seconds, distance = 1.0e9;
        const auto beats = timelineBeats();
        for (int i = 0; i < (int) beats.size(); ++i)
            if ((i + accentShift) % juce::jmax (1, beatsPerBar) == 0 && std::abs (beats[(size_t) i] - seconds) < distance)
            {
                distance = std::abs (beats[(size_t) i] - seconds);
                best = beats[(size_t) i];
            }
        return best;
    }

    // Quanto falta para `target`: em compassos ou tempos quando há batidas, senão em segundos.
    juce::String timeUntil (double seconds, double target, int beatsPerBar) const
    {
        const auto beats = timelineBeats();
        if (beats.empty()) return juce::String (juce::jmax (0, (int) std::ceil (target - seconds))) + " s";
        const int count = (int) (std::lower_bound (beats.begin(), beats.end(), target - 0.03)
                                 - std::lower_bound (beats.begin(), beats.end(), seconds));
        const int bar = juce::jmax (1, beatsPerBar);
        if (count > bar) return juce::String ((count + bar - 1) / bar) + " compassos";
        return juce::String (juce::jmax (1, count)) + (count > 1 ? " tempos" : " tempo");
    }

    // Uma linha para o músico: "Verso  ›  Refrão em 3 compassos".
    juce::String sectionText (double seconds, int beatsPerBar) const
    {
        if (markers.empty()) return {};
        const int now = sectionAt (seconds);
        auto text = now < 0 ? juce::String::fromUTF8 ("Início") : markers[(size_t) now].name;
        if (now + 1 < (int) markers.size())
            text << juce::String::fromUTF8 ("   ›   ") << markers[(size_t) (now + 1)].name << " em "
                 << timeUntil (seconds, markers[(size_t) (now + 1)].time, beatsPerBar);
        return text;
    }
};

inline juce::Colour sectionColour (const juce::String& name)
{
    // mesma parte, mesma cor ("Verso 1" e "Verso 2")
    const auto base = name.trimCharactersAtEnd (" 0123456789").toLowerCase();
    static const std::pair<const char*, juce::uint32> known[] { { "intro", 0xff5b6b80 }, { "verso", 0xff0663e6 },
        { "pr", 0xff7a28dc }, { "refr", 0xffe27a12 }, { "ponte", 0xff02b894 }, { "solo", 0xffc93a3a },
        { "instrumental", 0xff54a81f }, { "tag", 0xffe0278f }, { "final", 0xff8a6d3b } };
    for (auto& [prefix, colour] : known)
        if (base.startsWith (prefix)) return juce::Colour (colour);
    return juce::Colour (0xff46708a);
}

//==============================================================================
class MultitrackPlayer
{
public:
    MultitrackPlayer()
    {
        formats.registerBasicFormats();
        thread.startThread();
    }

    ~MultitrackPlayer() { unload(); }

    // Thread de mensagens. Devolve os nomes das faixas que não abriram.
    juce::StringArray load (Song& song)
    {
        std::vector<std::unique_ptr<Voice>> next;
        juce::StringArray failed;
        double longest = 0;
        for (auto& info : song.tracks)
        {
            auto* source = formats.createReaderFor (juce::File (info->file));
            if (source == nullptr) { failed.add (info->name); continue; }
            auto voice = std::make_unique<Voice>();
            voice->info = info.get();
            voice->sampleRate = source->sampleRate;
            longest = juce::jmax (longest, (double) source->lengthInSamples / source->sampleRate);
            voice->reader = std::make_unique<juce::BufferingAudioReader> (source, thread, (int) (source->sampleRate * 6.0));
            voice->reader->setReadTimeout (0);
            voice->disk.reset (formats.createReaderFor (juce::File (info->file)));
            next.push_back (std::move (voice));
        }

        unload();
        const juce::ScopedLock sl (lock);
        voices = std::move (next);
        loaded = &song;
        song.sourceLength = longest;
        parts = song.parts();
        beats = song.timelineBeats();
        accent = song.accentShift;
        length = song.length();
        position = 0.0;
        loadHeads();
        prime();
        return failed;
    }

    void unload()
    {
        std::vector<std::unique_ptr<Voice>> old;
        const juce::ScopedLock sl (lock);
        playing = false;
        old.swap (voices);
        loaded = nullptr;
        beats.clear();
        parts.clear();
        length = 0.0;
        position = 0.0;
    }

    void play()  { if (length > 0) { if (position >= length) seek (0); playing = true; } }
    void stop()  { playing = false; }
    void seek (double seconds)
    {
        const juce::ScopedLock sl (lock);
        position = juce::jlimit (0.0, length.load(), seconds);
        prime();
    }

    // Troca o mapa de batidas da música carregada.
    void setBeats (std::vector<double> next)
    {
        const juce::ScopedLock sl (lock);
        if (loaded != nullptr)
        {
            loaded->beats = next;
            next = loaded->timelineBeats();
        }
        beats.swap (next);
    }

    // Muda a edição da música carregada (cortes, repetições, silêncios) e passa a tocá-la assim.
    void edit (const std::function<void (Song&)>& change)
    {
        if (loaded == nullptr) return;
        const juce::ScopedLock sl (lock);
        change (*loaded);
        parts = loaded->parts();
        beats = loaded->timelineBeats();
        length = loaded->length();
        position = juce::jmin (position.load(), length.load());
        loadHeads();
        prime();
    }

    // Muda qual batida é o primeiro tempo do compasso.
    void setAccentShift (int shift)
    {
        if (loaded != nullptr) loaded->accentShift = shift;
        accent = shift;
    }

    // Thread de áudio: amostra (0..n-1) em que cai uma batida neste bloco, ou -1.
    // Chamar antes de process(). `number` recebe a ordem da batida na música.
    int beatInBlock (int n, double deviceRate, int& number) const
    {
        const juce::ScopedTryLock sl (lock);
        if (! sl.isLocked() || ! playing) return -1;
        const double start = position;
        const auto at = std::lower_bound (beats.begin(), beats.end(), start);
        if (at == beats.end() || *at >= start + n / deviceRate) return -1;
        number = (int) (at - beats.begin()) + accent;
        return juce::jlimit (0, n - 1, (int) ((*at - start) * deviceRate));
    }

    // Thread de áudio: posição em batidas (fracionária) da música em `seconds`; -1 se não há batidas.
    double beatsAt (double seconds) const
    {
        const juce::ScopedTryLock sl (lock);
        if (! sl.isLocked() || beats.size() < 2) return -1.0;
        const auto at = std::upper_bound (beats.begin(), beats.end(), seconds);
        const int next = juce::jlimit (1, (int) beats.size() - 1, (int) (at - beats.begin()));
        const double a = beats[(size_t) next - 1], b = beats[(size_t) next];
        return (double) (next - 1 + accent) + (seconds - a) / juce::jmax (1.0e-6, b - a);
    }

    // Há batidas e a música está tocando: o metrônomo segue a música.
    bool followsBeats() const
    {
        const juce::ScopedTryLock sl (lock);
        return sl.isLocked() && playing && ! beats.empty();
    }

    bool isPlaying() const     { return playing; }
    double getPosition() const { return position; }
    double getLength() const   { return length; }
    Song* song() const         { return loaded; }

    void prepare (int blockSize)
    {
        const juce::ScopedLock sl (lock);
        scratch.setSize (2, blockSize * 8 + 8);
        out.setSize (2, blockSize);
    }

    // Thread de áudio.
    void process (juce::AudioBuffer<float>& mix, juce::AudioBuffer<float>& direct, int n, double deviceRate)
    {
        const juce::ScopedTryLock sl (lock);
        if (! sl.isLocked() || ! playing) return;

        bool anySolo = false;
        for (auto& v : voices) anySolo = anySolo || v->info->solo;

        const double start = position;
        for (auto& v : voices)
        {
            render (*v, start, n, deviceRate);
            envelope (*v->info, start, n, deviceRate);

            auto& info = *v->info;
            info.eq.process (out.getWritePointer (0), out.getWritePointer (1), n, deviceRate);
            const bool audible = ! info.mute && (! anySolo || info.solo);
            const float gain = audible ? juce::Decibels::decibelsToGain (info.gainDb.load(), -60.0f) : 0.0f;
            info.peak = juce::jmax (out.getMagnitude (0, 0, n) * gain, info.peak.load() * 0.9f);
            info.peakRight = juce::jmax (out.getMagnitude (1, 0, n) * gain, info.peakRight.load() * 0.9f);
            route::add (info.output, out.getReadPointer (0), out.getReadPointer (1), n, gain, mix, direct);
        }

        position = start + n / deviceRate;
        if (position >= length) { playing = false; position = 0.0; }
    }

private:
    // começo de um pedaço, já na memória
    struct Head
    {
        juce::int64 start = 0;
        juce::AudioBuffer<float> audio;
    };

    struct Voice
    {
        TrackInfo* info = nullptr;
        std::unique_ptr<juce::BufferingAudioReader> reader;
        std::unique_ptr<juce::AudioFormatReader> disk;   // só a thread da interface
        std::vector<Head> heads;
        double sampleRate = 44100.0;
    };

    // tempo do arquivo que corresponde a `seconds` da música; `left` = quanto resta do pedaço
    double sourceAt (double seconds, double& left) const
    {
        double offset = 0.0;
        for (auto& p : parts)
        {
            const double span = p.end - p.start;
            if (seconds < offset + span)
            {
                left = offset + span - seconds;
                return p.start + seconds - offset;
            }
            offset += span;
        }
        left = 0.0;
        return parts.empty() ? seconds : parts.back().end + (seconds - offset);
    }

    // monta o bloco em `out`, trocando de pedaço no meio dele quando há um corte
    void render (Voice& v, double start, int n, double deviceRate)
    {
        const double ratio = v.sampleRate / deviceRate;
        out.clear();
        if (v.info->ownClips)
        {
            const bool smooth = ! v.info->click;
            for (auto& c : v.info->clips)
            {
                const double a = juce::jmax (start, c.at), b = juce::jmin (start + n / deviceRate, c.finish());
                if (b <= a) continue;
                const int from = juce::jlimit (0, n, juce::roundToInt ((a - start) * deviceRate));
                const int count = juce::jlimit (0, n, juce::roundToInt ((b - start) * deviceRate)) - from;
                if (count <= 0) continue;
                copy (v, c.start + (a - c.at), from, count, ratio);
                if (smooth)
                    for (int i = from; i < from + count; ++i)
                    {
                        const double t = start + i / deviceRate;
                        const double gain = juce::jlimit (0.0, 1.0, juce::jmin (t - c.at, c.finish() - t) / 0.003);
                        if (gain < 1.0)
                            for (int ch = 0; ch < 2; ++ch)
                                out.getWritePointer (ch)[i] *= (float) gain;
                    }
            }
            return;
        }
        for (int done = 0; done < n;)
        {
            double left = 0.0;
            const double source = sourceAt (start + done / deviceRate, left);
            const int count = left > 0.0 ? juce::jlimit (1, n - done, (int) std::ceil (left * deviceRate)) : n - done;
            copy (v, source, done, count, ratio);
            done += count;
        }
    }

    // lê `count` amostras do arquivo a partir de `source` segundos para out[offset...]
    void copy (Voice& v, double source, int offset, int count, double ratio)
    {
        const double first = source * v.sampleRate;
        const auto base = (juce::int64) first;
        const int needed = juce::jmin (scratch.getNumSamples(), (int) std::ceil (count * ratio) + 2);
        scratch.clear();
        v.reader->read (&scratch, 0, needed, base, true, true);   // também faz o disco ler adiante
        for (auto& head : v.heads)
            if (base >= head.start && base + needed <= head.start + head.audio.getNumSamples())
            {
                for (int ch = 0; ch < 2; ++ch)
                    scratch.copyFrom (ch, 0, head.audio, ch, (int) (base - head.start), needed);
                break;
            }
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* in = scratch.getReadPointer (ch);
            float* dest = out.getWritePointer (ch) + offset;
            double p = first - (double) base;
            for (int i = 0; i < count; ++i, p += ratio)
            {
                const int index = juce::jmin ((int) p, needed - 2);
                const float f = (float) (p - index);
                dest[i] = in[index] + f * (in[index + 1] - in[index]);
            }
        }
    }

    // trechos calados e uma emenda suave nos cortes, para não estalar
    void envelope (const TrackInfo& info, double start, int n, double deviceRate)
    {
        const bool joins = parts.size() > 1 && ! info.click && ! info.ownClips;   // o click começa exatamente na emenda
        if (! joins && info.silences.empty()) return;
        for (int i = 0; i < n; ++i)
        {
            const double t = start + i / deviceRate;
            double gain = 1.0;
            if (joins)
            {
                double at = 0.0;
                for (size_t k = 0; k + 1 < parts.size(); ++k)
                {
                    at += parts[k].end - parts[k].start;
                    gain = juce::jmin (gain, std::abs (t - at) / 0.003);
                }
            }
            for (auto& r : info.silences)
            {
                if (t >= r.start && t < r.end) gain = 0.0;
                else gain = juce::jmin (gain, (t < r.start ? r.start - t : t - r.end) / 0.005);
            }
            if (gain < 1.0)
                for (int ch = 0; ch < 2; ++ch)
                    out.getWritePointer (ch)[i] *= (float) gain;
        }
    }

    // Depois de um corte, repetição ou bloco movido, a leitura salta no arquivo e o buffer
    // do disco não chega a tempo. O primeiro segundo e meio de cada pedaço fica na memória.
    void loadHeads()
    {
        for (auto& v : voices)
        {
            std::vector<double> starts;
            if (v->info->ownClips)
                for (auto& c : v->info->clips) starts.push_back (c.start);
            else if (parts.size() > 1)
                for (auto& p : parts) starts.push_back (p.start);

            std::vector<Head> heads;
            for (double s : starts)
            {
                if (v->disk == nullptr) break;
                Head head;
                head.start = (juce::int64) (s * v->sampleRate);
                head.audio.setSize (2, (int) (v->sampleRate * 1.5));
                head.audio.clear();
                v->disk->read (&head.audio, 0, head.audio.getNumSamples(), head.start, true, true);
                heads.push_back (std::move (head));
            }
            v->heads = std::move (heads);
        }
    }

    // pede ao disco o trecho atual antes de tocar
    void prime()
    {
        juce::AudioBuffer<float> probe (2, 32);
        double left = 0.0;
        const double song = sourceAt (position, left);
        for (auto& v : voices)
        {
            double source = song;
            if (v->info->ownClips)
                for (auto& c : v->info->clips)
                    if (c.finish() > position)
                    {
                        source = c.start + juce::jmax (0.0, position - c.at);
                        break;
                    }
            v->reader->read (&probe, 0, 32, (juce::int64) (source * v->sampleRate), true, true);
        }
    }

    juce::AudioFormatManager formats;
    juce::TimeSliceThread thread { "multitrack" };
    juce::CriticalSection lock;
    std::vector<double> beats;
    std::vector<Region> parts;
    std::vector<std::unique_ptr<Voice>> voices;
    juce::AudioBuffer<float> scratch, out;
    Song* loaded = nullptr;
    std::atomic<bool> playing { false };
    std::atomic<int> accent { 0 };
    std::atomic<double> position { 0.0 }, length { 0.0 };
};
} // namespace cl
