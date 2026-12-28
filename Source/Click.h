#pragma once
// Faixa de click de uma música, gerada a partir das batidas detectadas.
#include <juce_audio_formats/juce_audio_formats.h>
#include <cmath>

namespace cl
{
// Grava um WAV mono com um bip em cada batida; o primeiro tempo do compasso é mais agudo.
// `shift` é o mesmo deslocamento usado pelo metrônomo: (batida + shift) % tempos == 0 é o tempo 1.
inline bool writeClickTrack (const juce::File& target, const std::vector<double>& beats,
                             int beatsPerBar, int shift, double length)
{
    constexpr double rate = 44100.0;
    if (beats.empty() || length <= 0.0 || length > 1800.0) return false;
    juce::AudioBuffer<float> audio (1, (int) (length * rate) + 1);
    audio.clear();
    auto* data = audio.getWritePointer (0);
    for (size_t i = 0; i < beats.size(); ++i)
    {
        const bool accent = ((int) i + shift) % juce::jmax (1, beatsPerBar) == 0;
        const double step = (accent ? 1760.0 : 1175.0) / rate * juce::MathConstants<double>::twoPi;
        const int start = (int) (juce::jmax (0.0, beats[i]) * rate);
        float level = accent ? 0.7f : 0.45f;
        for (int k = 0; k < 2000 && start + k < audio.getNumSamples(); ++k, level *= 0.997f)
            data[start + k] = (float) std::sin (step * k) * level;
    }
    juce::TemporaryFile temp (target);
    {
        std::unique_ptr<juce::OutputStream> stream = temp.getFile().createOutputStream();
        if (stream == nullptr) return false;
        auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                          .withSampleRate (rate).withNumChannels (1).withBitsPerSample (16));
        if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples())) return false;
    }
    return temp.overwriteTargetFileWithTemporary();
}
} // namespace cl
