#include <juce_audio_utils/juce_audio_utils.h>
#include "MainComponent.h"
#include "Panels.h"
#include "PianoRoll.h"
#include "Stems.h"
#include "Beats.h"
#include "Style.h"
#include <iostream>

namespace cl
{
class MainWindow : public juce::DocumentWindow
{
public:
    MainWindow() : juce::DocumentWindow ("Classic Live", colours::background, juce::DocumentWindow::allButtons)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (content = new MainComponent (true), true);
        setResizable (true, false);
        setResizeLimits (1100, 680, 10000, 10000);
        const auto screen = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        if (screen != nullptr)
            centreWithSize (juce::jmin (getWidth(), (int) screen->userBounds.getWidth()),
                            juce::jmin (getHeight(), (int) screen->userBounds.getHeight() - 30));
        setVisible (true);
        content->grabKeyboardFocus();
    }

    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    MainComponent* content = nullptr;
};

class App : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "Classic Live"; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override { return true; }   // a busca de plug-ins usa outro processo

    void initialise (const juce::String&) override
    {
        const auto args = getCommandLineParameterArray();

        if (args.contains ("--scan"))
        {
           #if JUCE_MAC
            juce::Process::setDockIconVisible (false);
           #endif
            setApplicationReturnValue (Host::runScanChild (args) ? 0 : 1);
            quit();
            return;
        }

        if (const int at = args.indexOf ("--separate"); at >= 0 && at + 3 < args.size())
        {
            juce::Process::setPriority (juce::Process::LowPriority);   // o áudio ao vivo vem primeiro
           #if JUCE_MAC
            juce::Process::setDockIconVisible (false);
           #endif
            setApplicationReturnValue (stems::runChild (juce::File (args[at + 1]), juce::File (args[at + 2]),
                                                        juce::File (args[at + 3])) ? 0 : 1);
            quit();
            return;
        }

        if (const int at = args.indexOf ("--style"); at >= 0 && at + 1 < args.size())   // diagnóstico: lê estilos (arquivos ou pasta)
        {
            juce::Array<juce::File> files;
            const juce::File given (args[at + 1]);
            if (given.isDirectory()) files = given.findChildFiles (juce::File::findFiles, true, "*.sty;*.prs;*.sst;*.bcs;*.fps;*.ace");
            else files.add (given);
            int bad = 0, total = 0;
            for (auto& f : files)
            {
                if (f.getFileName().startsWith ("._")) continue;
                ++total;
                juce::String error;
                auto st = style::load (f, error);
                if (st == nullptr) { ++bad; std::cout << "ERRO " << f.getFileName() << ": " << error << "\n"; continue; }
                if (files.size() == 1)
                {
                    std::cout << st->name << "  ppq " << st->ppq << "  " << st->tempo << " bpm\n";
                    if (const auto* a = st->find ("Main A"))
                        for (auto chord : { style::Chord { 0, style::ChordType::major }, style::Chord { 7, style::ChordType::minor }, style::Chord { 4, style::ChordType::dom7 } })
                        {
                            std::cout << "  Main A em " << style::chordName (chord) << ":";
                            for (int t = 2; t < 8; ++t)
                            {
                                int lo = 999, hi = -1;
                                for (auto& n : a->notes)
                                    if (a->rules[(size_t) n.source].track == t)
                                    {
                                        const int pitch = style::transpose (n.note, chord, a->rules[(size_t) n.source]);
                                        lo = juce::jmin (lo, pitch); hi = juce::jmax (hi, pitch);
                                    }
                                if (hi >= 0) std::cout << " " << style::trackName (t) << " " << lo << "-" << hi;
                            }
                            std::cout << "\n";
                        }
                    for (auto& sec : st->sections)
                    {
                        std::cout << "  " << sec.name << "  " << sec.length / (double) sec.barTicks (st->ppq) << " compassos  " << sec.beats << "/" << sec.unit << "  " << sec.notes.size() << " notas  faixas:";
                        std::array<int, 8> perTrack {};
                        for (auto& n : sec.notes) if (sec.rules[(size_t) n.source].track >= 0) ++perTrack[(size_t) sec.rules[(size_t) n.source].track];
                        for (int t = 0; t < 8; ++t) if (perTrack[(size_t) t] > 0) std::cout << " " << style::trackName (t) << "=" << perTrack[(size_t) t];
                        std::cout << "\n";
                    }
                }
            }
            std::cout << total << " estilos, " << bad << " com erro\n";
            setApplicationReturnValue (bad == 0 ? 0 : 1);
            quit();
            return;
        }

        if (const int at = args.indexOf ("--bpm"); at >= 0 && at + 1 < args.size())   // diagnóstico: BPM das faixas de uma pasta
        {
            juce::StringArray names, paths;
            for (auto& f : juce::File (args[at + 1]).findChildFiles (juce::File::findFiles, false, "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.m4a"))
                if (! f.getFileName().startsWith ("._")) { names.add (f.getFileNameWithoutExtension()); paths.add (f.getFullPathName()); }
            beats::Job job (names, paths, beats::modelFolder (Host::dataFolder()), false);
            const auto started = juce::Time::getMillisecondCounter();
            job.startThread();
            while (! job.finished) juce::Thread::sleep (50);
            std::cout << (job.usedModel ? "Beat This!" : "detector simples") << ": " << job.result.size() << " batidas em "
                      << (juce::Time::getMillisecondCounter() - started) / 1000.0 << " s" << std::endl;
            for (double t = 0; ! job.result.empty() && t < job.result.back(); t += 20.0)
                std::cout << (int) t << " s  " << beats::bpmAt (job.result, t + 10.0) << " BPM" << std::endl;
            setApplicationReturnValue (job.result.empty() ? 1 : 0);
            quit();
            return;
        }

        if (args.contains ("--scan-all"))   // diagnóstico: busca completa sem janela
        {
            host = std::make_unique<Host>();
            scanner = std::make_unique<PluginScanner> (*host);
            scanner->onProgress = [] (juce::String s) { std::cout << s << std::endl; };
            scanner->onFinished = [this] (int found, juce::StringArray failed)
            {
                std::cout << "encontrados " << found << "; sem resposta: " << failed.joinIntoString (", ") << std::endl;
                juce::MessageManager::callAsync ([this] { quit(); });
            };
            scanner->startThread();
            return;
        }

        if (const int at = args.indexOf ("--tools"); at >= 0 && at + 1 < args.size())   // captura das janelas auxiliares
        {
            Theme theme;
            juce::LookAndFeel::setDefaultLookAndFeel (&theme);
            {
                Engine engine;
                TunerPanel tuner (engine, 2);
                const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile (args[at + 1]);
                auto write = [&folder] (juce::Component& c, const char* name)
                {
                    auto out = folder.getChildFile (name).createOutputStream();
                    if (out != nullptr)
                        juce::PNGImageFormat().writeImageToStream (c.createComponentSnapshot (c.getLocalBounds()), *out);
                };
                write (tuner, "afinador.png");
            }
            juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
            quit();
            return;
        }

        if (const int at = args.indexOf ("--roll"); at >= 0 && at + 1 < args.size())   // captura do piano roll e do arpejador
        {
            Theme theme;
            juce::LookAndFeel::setDefaultLookAndFeel (&theme);
            {
                Engine engine;
                Strip strip;
                strip.name = "Bateria";
                strip.seq.bars = 2;
                strip.seq.edit ([] (std::vector<DrumHit>& h) { applyTemplate (h, drumTemplates()[1].steps, 2); });
                strip.seq.running = true;
                DrumRollPanel roll (engine, strip);
                ArpPanel arp (strip);
                const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile (args[at + 1]);
                auto write = [&folder] (juce::Component& c, const char* name)
                {
                    auto out = folder.getChildFile (name).createOutputStream();
                    if (out != nullptr)
                        juce::PNGImageFormat().writeImageToStream (c.createComponentSnapshot (c.getLocalBounds()), *out);
                };
                write (roll, "piano-roll.png");
                write (arp, "arpejador.png");
            }
            juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
            quit();
            return;
        }

        if (const int at = args.indexOf ("--screenshot"); at >= 0 && at + 1 < args.size())
        {
            const auto target = juce::File::getCurrentWorkingDirectory().getChildFile (args[at + 1]);
            MainComponent view (false);
            view.setSize (1280, 800);
            if (args.contains ("--demo")) view.newDemoConcert();
            if (const int e = args.indexOf ("--estilo"); e >= 0 && e + 1 < args.size()) view.showArranger (juce::File (args[e + 1]));
            if (args.contains ("--bateria")) view.showDrumMapDemo();
            if (args.contains ("--vs"))
            {
                view.showVsDemo();
                for (int i = 0; i < 100 && ! view.vsReady(); ++i) juce::Thread::sleep (50);
            }
            const auto image = view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f);
            juce::FileOutputStream out (target);
            bool ok = out.openedOk();
            if (ok)
            {
                out.setPosition (0);
                out.truncate();
                ok = juce::PNGImageFormat().writeImageToStream (image, out);
            }
            setApplicationReturnValue (ok ? 0 : 1);
            quit();
            return;
        }

        window = std::make_unique<MainWindow>();
        for (const auto& a : args)
            if (a.endsWithIgnoreCase (".classiclive") && juce::File::isAbsolutePath (a))
                window->content->openFile (juce::File (a));
    }

    void anotherInstanceStarted (const juce::String& line) override
    {
        const auto path = line.unquoted();
        if (window != nullptr && juce::File::isAbsolutePath (path))
            window->content->openFile (juce::File (path));
    }

    void systemRequestedQuit() override
    {
        if (window != nullptr)
            window->content->requestQuit ([] { juce::JUCEApplication::quit(); });
        else
            quit();
    }

    void shutdown() override { scanner.reset(); host.reset(); window.reset(); }

private:
    std::unique_ptr<MainWindow> window;
    std::unique_ptr<Host> host;
    std::unique_ptr<PluginScanner> scanner;
};
} // namespace cl

using ClassicLiveApp = cl::App;
START_JUCE_APPLICATION (ClassicLiveApp)
