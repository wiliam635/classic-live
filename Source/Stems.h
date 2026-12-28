#pragma once
// Modelo da separação, processo filho que separa e thread que o acompanha.
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include "Separator.h"

namespace cl::stems
{
// Spleeter de 5 faixas (Deezer, MIT) em ONNX, fixado numa revisão e conferido por SHA-256.
inline const char* const modelUrl = "https://huggingface.co/PaulChana/divider-models/resolve/158f7cf5c76b287d1aaba56cfee54c5757cbef26/spleeter_5stems/spleeter_5stems.onnx";
constexpr juce::int64 modelSize = 98464544;
inline const char* const modelHash = "1ecc2286c99002895b8c5ced1e5be949915bb4bc587c0b9426001179f3cace5e";

inline juce::File modelFile (const juce::File& dataFolder) { return dataFolder.getChildFile ("models").getChildFile ("spleeter-5stems.onnx"); }
inline bool modelReady (const juce::File& f)              { return f.getSize() == modelSize; }

// Uso pessoal: motor Demucs de 6 faixas (com guitarra) instalado à mão na pasta de dados.
// Não vai no instalador: os pesos do modelo não têm licença clara para distribuição.
inline juce::File personalEngine (const juce::File& dataFolder)
{
   #if JUCE_MAC && JUCE_ARM
    const auto exe = dataFolder.getChildFile ("motor").getChildFile ("demucs-mlx-swift");
    if (juce::SystemStats::getOperatingSystemType() >= juce::SystemStats::MacOS_14 && exe.existsAsFile()
        && dataFolder.getChildFile ("models/gpu/htdemucs_6s.safetensors").existsAsFile())
        return exe;
   #endif
    juce::ignoreUnused (dataFolder);
    return {};
}

// Modelo usado neste computador: a pasta do Demucs pessoal ou o arquivo do Spleeter.
inline juce::File modelFor (const juce::File& dataFolder)
{
    return personalEngine (dataFolder) != juce::File() ? dataFolder.getChildFile ("models/gpu") : modelFile (dataFolder);
}

// Ordem em que as faixas entram na música (só entram as que o motor gerou).
inline const char* const trackOrder[] { "Drum", "Bass", "Guitar", "Piano", "Vox", "Outros" };

// Baixa um arquivo e só o aceita se tiver o tamanho e o SHA-256 esperados. `percent` vai de 0 a 100.
bool fetch (const juce::String& url, juce::int64 size, const juce::String& hash, const juce::File& target,
            std::atomic<int>& percent, juce::Thread& thread);

// Processo filho: --separate <musica> <pasta de saida> <modelo>
bool runChild (const juce::File& input, const juce::File& folder, const juce::File& model);

// Baixa o modelo (se preciso) e separa, fora da thread da interface.
class Job : public juce::Thread
{
public:
    Job (juce::File song, juce::File outputFolder, juce::File modelPath)
        : juce::Thread ("separacao"), input (std::move (song)), folder (std::move (outputFolder)), model (std::move (modelPath)) {}
    ~Job() override { stopThread (20000); }

    std::atomic<int> percent { 0 };
    std::atomic<bool> downloading { false }, finished { false }, succeeded { false };
    const juce::File input, folder, model;
    void run() override;

private:
    bool download();
    void runDemucs (const juce::File& engine);
};
} // namespace cl::stems
