#pragma once
// Modo VS: músicas com várias faixas tocadas em sincronia, cada uma com sua saída.
#include "Eq.h"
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

struct TrackInfo
{
    juce::String name, file;
    std::atomic<float> gainDb { 0.0f }, peak { 0.0f }, peakRight { 0.0f };
    std::atomic<bool> mute { false }, solo { false };
    std::atomic<int> output { route::main };
    Eq eq;
    bool click = false;          // faixa de click gerada pelo programa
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
            next.push_back (std::move (voice));
        }

        unload();
        const juce::ScopedLock sl (lock);
        voices = std::move (next);
        loaded = &song;
        beats = song.beats;
        accent = song.accentShift;
        length = longest;
        position = 0.0;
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
        if (loaded != nullptr) loaded->beats = next;
        const juce::ScopedLock sl (lock);
        beats.swap (next);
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
            const double ratio = v->sampleRate / deviceRate;
            const double first = start * v->sampleRate;
            const auto base = (juce::int64) first;
            const int needed = juce::jmin (scratch.getNumSamples(), (int) std::ceil (n * ratio) + 2);
            scratch.clear();
            v->reader->read (&scratch, 0, needed, base, true, true);

            out.clear();
            for (int ch = 0; ch < 2; ++ch)
            {
                const float* in = scratch.getReadPointer (ch);
                float* dest = out.getWritePointer (ch);
                double p = first - (double) base;
                for (int i = 0; i < n; ++i, p += ratio)
                {
                    const int index = juce::jmin ((int) p, needed - 2);
                    const float f = (float) (p - index);
                    dest[i] = in[index] + f * (in[index + 1] - in[index]);
                }
            }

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
    struct Voice
    {
        TrackInfo* info = nullptr;
        std::unique_ptr<juce::BufferingAudioReader> reader;
        double sampleRate = 44100.0;
    };

    // pede ao disco o trecho atual antes de tocar
    void prime()
    {
        juce::AudioBuffer<float> probe (2, 32);
        for (auto& v : voices)
            v->reader->read (&probe, 0, 32, (juce::int64) (position * v->sampleRate), true, true);
    }

    juce::AudioFormatManager formats;
    juce::TimeSliceThread thread { "multitrack" };
    juce::CriticalSection lock;
    std::vector<double> beats;
    std::vector<std::unique_ptr<Voice>> voices;
    juce::AudioBuffer<float> scratch, out;
    Song* loaded = nullptr;
    std::atomic<bool> playing { false };
    std::atomic<int> accent { 0 };
    std::atomic<double> position { 0.0 }, length { 0.0 };
};
} // namespace cl
