#include "Stems.h"
#include "Beats.h"
#include <cstdio>

namespace cl::stems
{
bool runChild (const juce::File& input, const juce::File& folder, const juce::File& model)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (input));
    // limite de 20 minutos para não esgotar a memória
    if (reader == nullptr || reader->lengthInSamples <= 0 || reader->lengthInSamples > reader->sampleRate * 1200.0)
        return false;

    const int length = (int) reader->lengthInSamples;
    juce::AudioBuffer<float> source (2, length + 8);
    source.clear();
    if (! reader->read (&source, 0, length, 0, true, true)) return false;
    if (! beats::runtimeAvailable()) return false;

    const double ratio = reader->sampleRate / separatorRate;
    const int resampled = (int) (length / ratio);
    std::vector<float> channels[2];
    for (int ch = 0; ch < 2; ++ch)
    {
        channels[ch].assign ((size_t) resampled, 0.0f);
        if (std::abs (ratio - 1.0) < 1.0e-9)
            std::copy_n (source.getReadPointer (ch), resampled, channels[ch].begin());
        else
        {
            juce::LagrangeInterpolator interpolator;
            interpolator.process (ratio, source.getReadPointer (ch), channels[ch].data(), resampled);
        }
    }

    const int memory = juce::SystemStats::getMemorySizeInMegabytes();
    const int threads = juce::jlimit (1, 4, juce::jmin (juce::SystemStats::getNumPhysicalCpus() / 2, memory / 7000));
    int last = -1;
    const auto result = separateStems (model.getFullPathName().toStdString(), channels[0], channels[1], threads,
                                       [&last] (float value)
    {
        const int percent = juce::jlimit (0, 99, (int) (value * 100.0f));
        if (percent == last) return;
        last = percent;
        std::printf ("PROGRESS %d\n", percent);
        std::fflush (stdout);
    });
    if (result.empty() || ! folder.createDirectory()) return false;

    for (int s = 0; s < numStems; ++s)
    {
        const auto target = folder.getChildFile (juce::String (stemNames[s]) + ".wav");
        target.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = target.createOutputStream();
        if (stream == nullptr) return false;
        auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                          .withSampleRate (separatorRate).withNumChannels (2).withBitsPerSample (24));
        if (writer == nullptr) return false;
        const float* data[] { result[(size_t) s * 2].data(), result[(size_t) s * 2 + 1].data() };
        if (! writer->writeFromFloatArrays (data, 2, resampled)) return false;
    }
    return true;
}

bool fetch (const juce::String& url, juce::int64 size, const juce::String& hash, const juce::File& target,
            std::atomic<int>& percent, juce::Thread& thread)
{
    auto stream = juce::URL (url).createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                                                         .withConnectionTimeoutMs (20000));
    if (stream == nullptr || ! target.getParentDirectory().createDirectory()) return false;
    juce::TemporaryFile temp (target);
    {
        auto out = temp.getFile().createOutputStream();
        if (out == nullptr) return false;
        juce::HeapBlock<char> block (1 << 16);
        juce::int64 got = 0;
        while (! thread.threadShouldExit() && got < size)
        {
            const int n = stream->read (block, 1 << 16);
            if (n <= 0 || ! out->write (block, (size_t) n)) break;
            got += n;
            percent = (int) (got * 100 / size);
        }
    }
    // só aceita o arquivo exato que foi testado
    return ! thread.threadShouldExit() && temp.getFile().getSize() == size
           && juce::SHA256 (temp.getFile()).toHexString() == hash && temp.overwriteTargetFileWithTemporary();
}

bool Job::download()
{
    downloading = true;
    return fetch (modelUrl, modelSize, modelHash, model, percent, *this);
}

// O motor não informa o andamento; aqui só esperamos e renomeamos as faixas.
void Job::runDemucs (const juce::File& engine)
{
    percent = -1;
    const auto work = folder.getChildFile ("trabalho");
    if (! work.createDirectory()) return;

    juce::ChildProcess child;
    // um bloco por vez e sem a passada extra: medido como o ajuste que cabe em 8 GB
    if (! child.start (juce::StringArray { engine.getFullPathName(), "separate", input.getFullPathName(), "--model", "htdemucs_6s",
                                           "--cache", model.getFullPathName(), "--batch-size", "1", "--shifts", "0",
                                           "--memory-budget", "2500", "--format", "wav24", "--no-download",
                                           "--output", work.getFullPathName() }, 0))
        return;

    while (child.isRunning())
    {
        if (threadShouldExit()) { child.kill(); break; }
        wait (100);
    }

    bool ok = ! threadShouldExit() && child.getExitCode() == 0;
    const std::pair<const char*, const char*> names[] { { "drums", "Drum" }, { "bass", "Bass" },
                                                        { "guitar", "Guitar" }, { "piano", "Piano" },
                                                        { "vocals", "Vox" }, { "other", "Outros" } };
    for (auto& [from, to] : names)
    {
        const auto found = work.findChildFiles (juce::File::findFiles, true, juce::String (from) + ".wav");
        ok = ok && ! found.isEmpty()
             && found.getFirst().moveFileTo (folder.getChildFile (juce::String (to) + ".wav"));
    }
    work.deleteRecursively();
    succeeded = ok;
}

void Job::run()
{
    if (model.isDirectory())   // Demucs pessoal
    {
        const auto engine = model.getParentDirectory().getParentDirectory().getChildFile ("motor/demucs-mlx-swift");
        runDemucs (engine);
        finished = true;
        return;
    }

    if (modelReady (model) || download())
    {
        downloading = false;
        percent = 0;
        juce::ChildProcess child;
        const auto self = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
        if (! threadShouldExit()
            && child.start (juce::StringArray { self.getFullPathName(), "--separate", input.getFullPathName(),
                                                folder.getFullPathName(), model.getFullPathName() },
                            juce::ChildProcess::wantStdOut))
        {
            juce::String pending;
            char buffer[256];
            for (;;)
            {
                if (threadShouldExit()) { child.kill(); break; }
                const int n = child.readProcessOutput (buffer, sizeof (buffer));
                if (n <= 0)
                {
                    if (! child.isRunning()) break;
                    wait (100);
                    continue;
                }
                pending += juce::String (buffer, (size_t) n);
                const int at = pending.lastIndexOf ("PROGRESS ");
                if (at >= 0) percent = pending.substring (at + 9).getIntValue();
                pending = pending.substring (juce::jmax (0, pending.length() - 64));
            }
            succeeded = ! threadShouldExit() && child.waitForProcessToFinish (10000) && child.getExitCode() == 0;
        }
    }
    downloading = false;
    finished = true;
}
} // namespace cl::stems
