#pragma once
// Modelo da separação, processo filho que separa e thread que o acompanha.
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include "Separator.h"

namespace cl::stems
{
inline const char* const modelUrl = "https://huggingface.co/datasets/Retrobear/demucs.cpp/resolve/main/ggml-model-htdemucs-6s-f16.bin";
constexpr juce::int64 modelSize = 54855129;
inline const char* const modelHash = "09704f4ceae204e56e77d5eefd6ac71d7275be81fd507e6913371d59abcee856";

inline juce::File modelFile (const juce::File& dataFolder) { return dataFolder.getChildFile ("models").getChildFile ("htdemucs-6s.bin"); }
inline bool modelReady (const juce::File& f)              { return f.getSize() == modelSize; }

// Motor de GPU (demucs-mlx-swift), só em Apple Silicon com macOS 14+. Vazio nos demais.
inline juce::File gpuEngine()
{
   #if JUCE_MAC && JUCE_ARM
    const auto exe = juce::File::getSpecialLocation (juce::File::currentApplicationFile)
                         .getChildFile ("Contents/Resources/motor/demucs-mlx-swift");
    if (juce::SystemStats::getOperatingSystemType() >= juce::SystemStats::MacOS_14 && exe.existsAsFile())
        return exe;
   #endif
    return {};
}

// Pasta/arquivo do modelo conforme o motor deste computador.
inline juce::File modelFor (const juce::File& dataFolder)
{
    return gpuEngine() != juce::File() ? dataFolder.getChildFile ("models").getChildFile ("gpu") : modelFile (dataFolder);
}
inline bool installed (const juce::File& dataFolder)
{
    const auto model = modelFor (dataFolder);
    return gpuEngine() != juce::File() ? model.getChildFile ("htdemucs_6s.safetensors").existsAsFile() : modelReady (model);
}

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
    void runGpu (const juce::File& engine);
};
} // namespace cl::stems
