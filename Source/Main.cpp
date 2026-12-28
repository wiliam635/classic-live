#include "EqPanel.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include "MainComponent.h"
#include "Panels.h"
#include "Tracks.h"
#include "Stems.h"
#include "Beats.h"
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
                Strip keys;
                keys.name = "Piano";
                keys.seq.noteMode = true;
                keys.seq.bars = 2;
                keys.seq.edit ([] (std::vector<DrumHit>& h)
                {
                    for (int bar = 0; bar < 2; ++bar)
                        for (int n : { bar == 0 ? 60 : 62, bar == 0 ? 64 : 65, bar == 0 ? 67 : 69 })
                            h.push_back ({ bar * 1920, n, 96, 1800 });
                    h.push_back ({ 0, 48, 110, 960 });
                    h.push_back ({ 960, 55, 100, 960 });
                    h.push_back ({ 1920, 50, 110, 960 });
                    h.push_back ({ 2880, 57, 100, 960 });
                });
                DrumRollPanel notes (engine, keys);
                write (notes, "piano-roll-notas.png");
                {
                    Eq eq;
                    applyEqPreset (eq, eqPresets()[1].bands);
                    EqPanel panel (eq, "Bumbo");
                    juce::Random random (7);
                    float l[512], r[512], brown = 0.0f;
                    for (int block = 0; block < 40; ++block)
                    {
                        for (int i = 0; i < 512; ++i)
                        {
                            brown = brown * 0.97f + (random.nextFloat() - 0.5f) * 0.12f;
                            l[i] = r[i] = brown * 0.5f + (random.nextFloat() - 0.5f) * 0.03f;
                        }
                        eq.process (l, r, 512, 48000.0);
                        if (block % 3 == 2) panel.analyserView().analyse();
                    }
                    write (panel, "eq.png");
                }
                write (roll, "piano-roll.png");
                engine.setConcert (std::make_unique<Concert>());
                auto demo = std::make_unique<Patch>();
                demo->name = "Louvor";
                auto concert = std::make_unique<Concert>();
                for (const char* name : { "Bateria", "Piano" })
                {
                    auto s2 = std::make_unique<Strip>();
                    s2->name = name;
                    s2->seq.bars = 2;
                    const auto copy = juce::String (name) == "Piano" ? keys.seq.copy() : strip.seq.copy();
                    s2->seq.edit ([&copy] (std::vector<DrumHit>& h) { h = copy; });
                    demo->strips.push_back (std::move (s2));
                }
                auto* shown = demo.get();
                auto set = std::make_unique<Set>();
                set->patches.push_back (std::move (demo));
                concert->sets.push_back (std::move (set));
                engine.setConcert (std::move (concert));
                engine.activate (shown);
                shown->strips[0]->seq.running = true;
                TracksPanel tracks (engine);
                write (tracks, "trilhas.png");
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
