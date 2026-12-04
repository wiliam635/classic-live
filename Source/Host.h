#pragma once
// Plug-ins (VST3 e Audio Unit): lista, busca em processo separado, instanciação e
// leitura/gravação do concerto.
#include "Engine.h"

namespace cl
{
class Host
{
public:
    Host();

    juce::AudioPluginFormatManager formats;
    juce::KnownPluginList known;

    static juce::File dataFolder();
    void saveKnownList() const;

    // Executado no processo filho: --scan <formato> <identificador> <saida.xml>
    static bool runScanChild (const juce::StringArray& args);

    using Created = std::function<void (std::unique_ptr<Slot>, juce::String error)>;
    // Sempre entrega um slot; se o plug-in falhar, o slot guarda o estado e vem sem plug-in.
    void createSlot (const juce::PluginDescription&, const juce::MemoryBlock& state,
                     double rate, int block, Created);

private:
    juce::File listFile() const { return dataFolder().getChildFile ("plugins.xml"); }
};

//==============================================================================
class PluginScanner : public juce::Thread
{
public:
    // Com `vst3File`, verifica só esse arquivo; sem ele, todos os plug-ins instalados.
    explicit PluginScanner (Host&, juce::String vst3File = {});
    ~PluginScanner() override;

    std::function<void (juce::String)> onProgress;
    std::function<void (int found, juce::StringArray failed)> onFinished;
    void run() override;

    juce::Array<juce::PluginDescription> results;   // ler somente depois de onFinished

private:
    // falso se o plug-in não respondeu
    bool scan (juce::AudioPluginFormat&, const juce::String& id);

    struct Item { juce::AudioPluginFormat* format; juce::String id; };
    void work (const std::vector<Item>&, int threads);

    juce::CriticalSection resultLock;
    juce::StringArray failures;
    int done = 0, total = 0;

    Host& host;
    const juce::String singleFile;
};

//==============================================================================
std::unique_ptr<juce::XmlElement> concertToXml (const Concert&, int activeIndex, double bpm);

// Carrega em sequência todos os plug-ins; `done` recebe o concerto pronto.
void loadConcert (Host&, std::unique_ptr<juce::XmlElement>, double rate, int block,
                  std::function<void (juce::String status)> progress,
                  std::function<void (std::unique_ptr<Concert>, int activeIndex, double bpm, juce::StringArray problems)> done);

std::unique_ptr<juce::XmlElement> stripToXml (const Strip&);
std::unique_ptr<juce::XmlElement> patchToXml (const Patch&);
} // namespace cl
