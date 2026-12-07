#pragma once
// Detecção das batidas de uma música, inclusive com andamento variável. Só C++ padrão.
#include <algorithm>
#include <cmath>
#include <vector>
#include <juce_audio_formats/juce_audio_formats.h>
#include <atomic>
#include "BeatThis.h"
#include "Stems.h"

namespace cl::beats
{
// Força de ataque (aumento de energia em graves, médios e agudos), 100 quadros por segundo.
inline std::vector<float> onsets (const float* audio, int frames, int hop, double sampleRate)
{
    std::vector<float> onset ((size_t) frames, 0.0f);
    const float low = (float) (1.0 - std::exp (-6.2831853 * 150.0 / sampleRate));
    const float high = (float) (1.0 - std::exp (-6.2831853 * 2500.0 / sampleRate));
    float a = 0, b = 0, previous[3] {};
    for (int f = 0; f < frames; ++f)
    {
        double energy[3] {};
        for (int i = f * hop; i < (f + 1) * hop; ++i)
        {
            const float x = audio[i];
            a += low * (x - a);
            b += high * (x - b);
            const float band[3] { a, b - a, x - b };
            for (int k = 0; k < 3; ++k) energy[k] += (double) band[k] * band[k];
        }
        for (int k = 0; k < 3; ++k)
        {
            const float level = (float) std::log1p (1000.0 * std::sqrt (energy[k] / hop));
            if (f > 0) onset[(size_t) f] += std::max (0.0f, level - previous[k]);
            previous[k] = level;
        }
    }
    // tira a média local e normaliza
    std::vector<double> sum ((size_t) frames + 1, 0.0);
    for (int f = 0; f < frames; ++f) sum[(size_t) f + 1] = sum[(size_t) f] + onset[(size_t) f];
    double square = 0;
    for (int f = 0; f < frames; ++f)
    {
        const int from = std::max (0, f - 50), to = std::min (frames, f + 51);
        onset[(size_t) f] = std::max (0.0f, onset[(size_t) f] - (float) ((sum[(size_t) to] - sum[(size_t) from]) / (to - from)));
        square += (double) onset[(size_t) f] * onset[(size_t) f];
    }
    const float deviation = (float) std::sqrt (square / frames);
    if (deviation < 1.0e-4f) return std::vector<float> ((size_t) frames, 0.0f);
    for (auto& v : onset) v /= deviation;
    return onset;
}

// Onde o sinal está de fato tocando (e não só vazamento): 1 ou 0 por quadro.
inline std::vector<float> presence (const float* audio, int frames, int hop)
{
    std::vector<double> level ((size_t) frames);
    for (int f = 0; f < frames; ++f)
    {
        double e = 0;
        for (int i = f * hop; i < (f + 1) * hop; ++i) e += (double) audio[i] * audio[i];
        level[(size_t) f] = std::sqrt (e / hop);
    }
    // maior valor em ±1,5 s, comparado ao volume típico dos ataques da música
    std::vector<double> around ((size_t) frames);
    for (int f = 0; f < frames; ++f)
        around[(size_t) f] = *std::max_element (level.begin() + std::max (0, f - 150), level.begin() + std::min (frames, f + 151));
    auto sorted = around;
    std::sort (sorted.begin(), sorted.end());
    const double threshold = std::max (1.0e-4, 0.12 * sorted[(size_t) (frames * 9 / 10)]);
    std::vector<float> on ((size_t) frames);
    for (int f = 0; f < frames; ++f) on[(size_t) f] = around[(size_t) f] > threshold ? 1.0f : 0.0f;
    return on;
}

// Instantes (em segundos) de cada batida; vazio se não houver pulso reconhecível.
// `audio` é a bateria (ou click) quando existir, e `others` o restante, usado onde ela se cala.
inline std::vector<double> detect (const float* audio, int numSamples, double sampleRate,
                                   const float* others = nullptr)
{
    const int hop = (int) std::lround (sampleRate / 100.0);
    if (hop <= 0 || numSamples / hop < 400) return {};
    const int frames = numSamples / hop;
    const double fps = sampleRate / hop;

    // 1. ataques da bateria; nos trechos sem ela, os dos outros instrumentos, com peso menor
    auto onset = onsets (audio, frames, hop, sampleRate);
    std::vector<float> reliable ((size_t) frames, 1.0f);
    if (others != nullptr)
    {
        reliable = presence (audio, frames, hop);
        const auto rest = onsets (others, frames, hop, sampleRate);
        for (int f = 0; f < frames; ++f)
            if (reliable[(size_t) f] == 0.0f) onset[(size_t) f] = 0.2f * rest[(size_t) f];
    }
    if (*std::max_element (onset.begin(), onset.end()) <= 0.0f) return {};

    // 2. período em janelas de 8 s (60 a 200 BPM), com caminho suave entre elas
    const int minLag = (int) (fps * 60.0 / 200.0), maxLag = (int) (fps * 60.0 / 60.0) + 1;
    const int lags = maxLag - minLag + 1;
    const int window = std::min (frames, (int) (fps * 8.0)), step = (int) (fps * 2.0);
    const int windows = 1 + std::max (0, (frames - window + step - 1) / step);
    std::vector<float> score ((size_t) (windows * lags), 0.0f);
    std::vector<int> from ((size_t) (windows * lags), 0);
    // andamento dominante onde há bateria: impede saltar entre a contagem simples e a dobrada
    int lowest = 0, highest = lags - 1;
    {
        std::vector<double> total ((size_t) lags, 0.0);
        std::vector<float> ac ((size_t) (maxLag * 2 + 2), 0.0f);
        for (int lag = minLag; lag < (int) ac.size() && lag < frames; ++lag)
        {
            double s = 0;
            for (int i = 0; i + lag < frames; ++i)
                s += (double) onset[(size_t) i] * onset[(size_t) (i + lag)] * reliable[(size_t) i] * reliable[(size_t) (i + lag)];
            ac[(size_t) lag] = (float) s;
        }
        // janelas curtas toleram o andamento variar: soma os vizinhos de cada período
        for (int l = 0; l < lags; ++l)
        {
            const int lag = minLag + l;
            const float octaves = (float) std::log2 (60.0 * fps / lag / 120.0);
            double here = 0;
            for (int d = -1; d <= 1; ++d)
                here += ac[(size_t) std::max (minLag, lag + d)] + 0.5 * ac[(size_t) (lag * 2 + d)];
            total[(size_t) l] = here * std::exp (-0.5 * octaves * octaves / 0.81);
        }
        const int best = minLag + (int) (std::max_element (total.begin(), total.end()) - total.begin());
        lowest = std::max (0, (int) (best / 1.35) - minLag);
        highest = std::min (lags - 1, (int) (best * 1.35) - minLag);
    }
    for (int w = 0; w < windows; ++w)
    {
        const int start = std::min (w * step, frames - window);
        std::vector<float> ac ((size_t) (maxLag * 2 + 2), 0.0f);
        for (int lag = minLag; lag < (int) ac.size() && lag < window; ++lag)
        {
            float s = 0;
            for (int i = start; i + lag < start + window; ++i) s += onset[(size_t) i] * onset[(size_t) (i + lag)];
            ac[(size_t) lag] = s / (float) (window - lag);
        }
        float top = 1.0e-9f;
        std::vector<float> here ((size_t) lags);
        for (int l = 0; l < lags; ++l)
        {
            const int lag = minLag + l;
            const float octaves = (float) std::log2 (60.0 * fps / lag / 120.0);
            here[(size_t) l] = (ac[(size_t) lag] + 0.5f * ac[(size_t) (lag * 2)]) * std::exp (-0.5f * octaves * octaves / 0.81f);
            top = std::max (top, here[(size_t) l]);
        }
        float clarity = 0;
        for (int i = start; i < start + window; ++i) clarity += reliable[(size_t) i];
        clarity /= (float) window;
        const float weight = 0.02f + clarity * clarity;
        for (int l = 0; l < lags; ++l)
        {
            float best = 0;
            int arg = l;
            if (w > 0)
            {
                best = -1.0e30f;
                for (int p = 0; p < lags; ++p)
                {
                    const float change = (float) std::log2 ((double) (minLag + l) / (minLag + p));
                    const float value = score[(size_t) ((w - 1) * lags + p)] - 25.0f * change * change;
                    if (value > best) { best = value; arg = p; }
                }
            }
            score[(size_t) (w * lags + l)] = l < lowest || l > highest ? -1.0e9f : best + weight * here[(size_t) l] / top;
            from[(size_t) (w * lags + l)] = arg;
        }
    }
    std::vector<float> lagOf ((size_t) windows);
    {
        const auto last = score.begin() + (windows - 1) * lags;
        int l = (int) (std::max_element (last, last + lags) - last);
        for (int w = windows - 1; w >= 0; --w)
        {
            lagOf[(size_t) w] = (float) (minLag + l);
            l = from[(size_t) (w * lags + l)];
        }
    }

    // 3. programação dinâmica: batidas nos ataques, com intervalos perto do período local
    std::vector<float> total ((size_t) frames, 0.0f);
    std::vector<int> back ((size_t) frames, -1);
    std::vector<float> periodAt ((size_t) frames);
    for (int f = 0; f < frames; ++f)
    {
        const double position = std::clamp ((f - window / 2) / (double) step, 0.0, (double) (windows - 1));
        const int w = (int) position, next = std::min (w + 1, windows - 1);
        const float period = lagOf[(size_t) w] + (float) (position - w) * (lagOf[(size_t) next] - lagOf[(size_t) w]);
        periodAt[(size_t) f] = period;
        float best = 0;
        for (int p = std::max (0, f - (int) (period * 2.0f)); p <= f - (int) (period * 0.5f); ++p)
        {
            const float error = std::log ((float) (f - p) / period);
            const float value = total[(size_t) p] - (reliable[(size_t) f] > 0 ? 100.0f : 400.0f) * error * error;
            if (value > best) { best = value; back[(size_t) f] = p; }
        }
        total[(size_t) f] = onset[(size_t) f] + best;
    }
    const int tail = std::max (0, frames - (int) periodAt.back() * 4);
    int at = (int) (std::max_element (total.begin() + tail, total.end()) - total.begin());
    std::vector<double> result;
    for (; at >= 0; at = back[(size_t) at])
        result.push_back ((at + 0.5) / fps);
    std::reverse (result.begin(), result.end());
    if (result.size() < 8) return {};

    // início e fim sem ataques seguem no andamento do trecho vizinho
    {
        auto gap = [&result] (size_t from) { return (result[from + 7] - result[from]) / 7.0; };
        const double head = gap (0), foot = gap (result.size() - 8), length = (double) frames / fps;
        std::vector<double> before;
        for (double t = result.front() - head; t > 0.0; t -= head) before.push_back (t);
        result.insert (result.begin(), before.rbegin(), before.rend());
        for (double t = result.back() + foot; t < length; t += foot) result.push_back (t);
    }

    // suaviza o tremor de um quadro sem perder as mudanças de andamento
    const auto raw = result;
    for (size_t i = 1; i + 1 < raw.size(); ++i)
        result[i] = 0.25 * raw[i - 1] + 0.5 * raw[i] + 0.25 * raw[i + 1];
    return result;
}

// BPM em torno de um instante (mediana dos intervalos vizinhos); 0 sem batidas.
inline double bpmAt (const std::vector<double>& beats, double seconds)
{
    const int count = (int) beats.size();
    if (count < 2) return 0.0;
    const int at = (int) (std::upper_bound (beats.begin(), beats.end(), seconds) - beats.begin());
    std::vector<double> gaps;
    const int first = std::clamp (at - 4, 0, std::max (0, count - 9));
    for (int i = first; i + 1 < count && gaps.size() < 8; ++i)
        gaps.push_back (beats[(size_t) i + 1] - beats[(size_t) i]);
    std::sort (gaps.begin(), gaps.end());
    return 60.0 / gaps[gaps.size() / 2];
}

// Correção manual quando a detecção pega o dobro ou a metade.
inline std::vector<double> doubled (const std::vector<double>& beats)
{
    std::vector<double> out;
    for (size_t i = 0; i < beats.size(); ++i)
    {
        out.push_back (beats[i]);
        if (i + 1 < beats.size()) out.push_back (0.5 * (beats[i] + beats[i + 1]));
    }
    return out;
}
inline std::vector<double> halved (const std::vector<double>& beats)
{
    std::vector<double> out;
    for (size_t i = 0; i < beats.size(); i += 2) out.push_back (beats[i]);
    return out;
}

// ---- Beat This! (modelo treinado, acha o pulso também sem bateria) ----
inline const char* const modelBase = "https://huggingface.co/musetric/beat-this-onnx/resolve/25308706dda545c0d5950065bb0604ad71bcf1f5/";
struct ModelFile { const char* name; juce::int64 size; const char* hash; };
inline const ModelFile modelFiles[] {
    { "beat_this.onnx", 190649026, "1337dc6c21257ed6b803418efc320df42b5d8eb296ef16648ef60457cd4b9e55" },
    { "mel-filterbank.bin", 262656, "1ee975d96f44ccf2c3bfe37825c1c1f0b089f5703c7a12a84b1f0a3bce004533" } };

inline juce::File modelFolder (const juce::File& dataFolder) { return dataFolder.getChildFile ("models").getChildFile ("beat-this"); }
inline bool modelInstalled (const juce::File& folder)
{
    for (auto& f : modelFiles)
        if (folder.getChildFile (f.name).getSize() != f.size) return false;
    return true;
}
// A biblioteca do ONNX Runtime que vem no app. Falha em Macs antigos (precisa do macOS 13.4).
inline bool runtimeAvailable()
{
   #if JUCE_MAC
    const auto file = juce::File::getSpecialLocation (juce::File::currentApplicationFile)
                          .getChildFile ("Contents/Frameworks/libonnxruntime.1.23.2.dylib");
   #else
    const auto file = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("onnxruntime.dll");
   #endif
    return file.existsAsFile() && beatthis::loadRuntime (file.getFullPathName().toStdString());
}

// Mono em 22050 Hz para o modelo, com filtro contra rebatimento antes de reduzir a taxa.
inline std::vector<float> toModelRate (std::vector<float> mono, double rate)
{
    if (std::abs (rate - beatthis::sampleRate) < 1.0 || mono.empty()) return mono;
    if (rate > beatthis::sampleRate)
        for (int pass = 0; pass < 2; ++pass)
        {
            juce::IIRFilter filter;
            filter.setCoefficients (juce::IIRCoefficients::makeLowPass (rate, 0.45 * beatthis::sampleRate));
            filter.processSamples (mono.data(), (int) mono.size());
        }
    const double ratio = rate / beatthis::sampleRate;
    std::vector<float> out ((size_t) ((double) mono.size() / ratio));
    juce::LagrangeInterpolator interpolator;
    interpolator.process (ratio, mono.data(), out.data(), (int) out.size(), (int) mono.size(), 0);
    return out;
}

// Analisa as faixas de uma música fora da thread da interface.
// Com uma faixa de click, segue o click. Senão usa o Beat This! na mistura de todas as faixas
// (baixando o modelo se permitido) e, se ele não estiver disponível, o detector antigo.
class Job : public juce::Thread
{
public:
    Job (juce::StringArray names, juce::StringArray paths, juce::File model = {}, bool mayDownload = false)
        : juce::Thread ("batidas"), modelDir (std::move (model)), download (mayDownload)
    {
        for (int i = 0; i < names.size(); ++i)
        {
            if (names[i].containsIgnoreCase ("click")) { if (click.isEmpty()) click = paths[i]; }
            else mix.add (paths[i]);
        }
        for (auto* wanted : { "drum", "bateria" })
            for (int i = 0; i < names.size() && lead.isEmpty(); ++i)
                if (names[i].containsIgnoreCase (wanted) && ! names[i].containsIgnoreCase ("click")) lead = paths[i];
    }
    ~Job() override { cancel = true; stopThread (20000); }

    std::atomic<bool> finished { false }, downloading { false };
    std::atomic<int> percent { 0 };
    std::vector<double> result;   // ler só depois de `finished`
    bool usedModel = false;       // idem

    void run() override
    {
        if (click.isEmpty() && modelDir != juce::File() && runtimeAvailable() && (modelInstalled (modelDir) || fetchModel()))
        {
            downloading = false;
            double rate = 0;
            auto mono = sum (mix, rate);
            std::string error;
            if (! threadShouldExit() && rate > 0)
            {
                juce::MemoryBlock model, bank;
                modelDir.getChildFile (modelFiles[0].name).loadFileAsData (model);
                modelDir.getChildFile (modelFiles[1].name).loadFileAsData (bank);
                const std::vector<char> modelBytes ((const char*) model.getData(), (const char*) model.getData() + model.getSize());
                model.reset();
                const std::vector<float> filterbank ((const float*) bank.getData(), (const float*) bank.getData() + bank.getSize() / sizeof (float));
                result = beatthis::detect (toModelRate (std::move (mono), rate), modelBytes, filterbank, cancel, error);
                usedModel = result.size() >= 4;
                if (! usedModel) { result.clear(); DBG ("Beat This!: " << error); }
            }
        }
        downloading = false;
        if (! usedModel && ! threadShouldExit())
        {
            // detector antigo: segue o click ou a bateria, com as demais faixas como apoio
            double rate = 0;
            juce::StringArray rest;
            for (auto& path : mix) if (click.isNotEmpty() || path != lead) rest.add (path);
            const bool guided = click.isNotEmpty() || lead.isNotEmpty();
            const auto leading = click.isNotEmpty() ? juce::StringArray (click) : lead.isNotEmpty() ? juce::StringArray (lead) : mix;
            auto main = sum (leading, rate);
            auto others = guided ? sum (rest, rate) : std::vector<float>();
            if (! others.empty())
            {
                const auto length = std::max (main.size(), others.size());
                main.resize (length, 0.0f);
                others.resize (length, 0.0f);
            }
            if (! threadShouldExit() && rate > 0)
                result = detect (main.data(), (int) main.size(), rate, others.empty() ? nullptr : others.data());
        }
        finished = true;
    }

private:
    bool fetchModel()
    {
        if (! download) return false;
        downloading = true;
        for (auto& f : modelFiles)
        {
            const auto target = modelDir.getChildFile (f.name);
            if (target.getSize() != f.size
                && ! stems::fetch (juce::String (modelBase) + f.name, f.size, f.hash, target, percent, *this))
                return false;
        }
        return true;
    }

    // Soma em mono (média L/R) das faixas, na taxa da primeira. Até 20 minutos.
    std::vector<float> sum (const juce::StringArray& paths, double& rate)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::vector<float> mono;
        juce::AudioBuffer<float> block (2, 1 << 15);
        for (auto& path : paths)
        {
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (juce::File (path)));
            if (reader == nullptr) continue;
            if (rate == 0) rate = reader->sampleRate;
            if (std::abs (reader->sampleRate - rate) > 1.0) continue;
            const auto length = std::min (reader->lengthInSamples, (juce::int64) (rate * 1200.0));
            if ((juce::int64) mono.size() < length) mono.resize ((size_t) length, 0.0f);
            for (juce::int64 at = 0; at < length && ! threadShouldExit(); at += block.getNumSamples())
            {
                const int n = (int) std::min ((juce::int64) block.getNumSamples(), length - at);
                reader->read (&block, 0, n, at, true, true);
                for (int i = 0; i < n; ++i)
                    mono[(size_t) (at + i)] += 0.5f * (block.getSample (0, i) + block.getSample (1, i));
            }
        }
        return mono;
    }

    juce::String click, lead;
    juce::StringArray mix;
    const juce::File modelDir;
    const bool download;
    std::atomic<bool> cancel { false };
};
} // namespace cl::beats
