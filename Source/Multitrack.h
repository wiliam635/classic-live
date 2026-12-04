#pragma once
// Modo VS: músicas com várias faixas tocadas em sincronia, cada uma com sua saída.
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>

namespace cl
{
constexpr int maxOutputs = 32;

// Destino de áudio: -1 = mixagem principal; senão saída física (mono ou par estéreo).
namespace route
{
    constexpr int main = -1;
    inline int mono (int channel)   { return channel * 2; }
    inline int stereo (int channel) { return channel * 2 + 1; }
    inline int channel (int r)      { return r / 2; }
    inline bool isStereo (int r)    { return (r & 1) != 0; }

    inline juce::String name (int r)
    {
        if (r < 0) return juce::String::fromUTF8 ("Mix principal");
        const int c = channel (r) + 1;
        return isStereo (r) ? juce::String::fromUTF8 ("Saídas ") + juce::String (c) + "-" + juce::String (c + 1)
                            : juce::String::fromUTF8 ("Saída ") + juce::String (c);
    }

    // Soma um sinal estéreo no destino. Saída que não existe fica muda (nunca vai para o P.A.).
    inline void add (int r, const float* left, const float* right, int n, float gain,
                     juce::AudioBuffer<float>& mix, juce::AudioBuffer<float>& direct)
    {
        if (r < 0)
        {
            mix.addFrom (0, 0, left, n, gain);
            mix.addFrom (1, 0, right, n, gain);
            return;
        }
        const int c = channel (r);
        if (c >= direct.getNumChannels()) return;
        if (isStereo (r))
        {
            direct.addFrom (c, 0, left, n, gain);
            if (c + 1 < direct.getNumChannels()) direct.addFrom (c + 1, 0, right, n, gain);
        }
        else
        {
            direct.addFrom (c, 0, left, n, gain * 0.5f);
            direct.addFrom (c, 0, right, n, gain * 0.5f);
        }
    }
}

struct TrackInfo
{
    juce::String name, file;
    std::atomic<float> gainDb { 0.0f }, peak { 0.0f }, peakRight { 0.0f };
    std::atomic<bool> mute { false }, solo { false };
    std::atomic<int> output { route::main };
};

struct Song
{
    juce::String name { "Nova música" };
    std::vector<std::unique_ptr<TrackInfo>> tracks;
};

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
    std::vector<std::unique_ptr<Voice>> voices;
    juce::AudioBuffer<float> scratch, out;
    Song* loaded = nullptr;
    std::atomic<bool> playing { false };
    std::atomic<double> position { 0.0 }, length { 0.0 };
};
} // namespace cl
