#include <juce_audio_utils/juce_audio_utils.h>
#include "MainComponent.h"
#include "Panels.h"
#include "Stems.h"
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
                engine.concert->mappings = { { 20, "next", 0.0f, 1.0f }, { 74, "knob0", 0.2f, 0.8f }, { 74, "aux0", 1.0f, 0.0f } };
                MappingPanel mappings (engine, [] (juce::String) {});
                TunerPanel tuner (engine, 2);
                const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile (args[at + 1]);
                auto write = [&folder] (juce::Component& c, const char* name)
                {
                    auto out = folder.getChildFile (name).createOutputStream();
                    if (out != nullptr)
                        juce::PNGImageFormat().writeImageToStream (c.createComponentSnapshot (c.getLocalBounds()), *out);
                };
                write (mappings, "mapeamentos.png");
                write (tuner, "afinador.png");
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
