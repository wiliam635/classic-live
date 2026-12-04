#pragma once
// Tela do modo VS: lista de músicas, transporte e faixas.
#include "Engine.h"
#include "Theme.h"
#include "Host.h"
#include "Stems.h"

namespace cl
{
inline juce::PopupMenu outputMenu (int current, int outputs, std::function<void (int)> choose)
{
    juce::PopupMenu menu;
    menu.addItem (route::name (route::main), true, current == route::main, [choose] { choose (route::main); });
    menu.addSeparator();
    for (int c = 0; c < outputs; ++c)
        menu.addItem (route::name (route::mono (c)), true, current == route::mono (c), [choose, c] { choose (route::mono (c)); });
    menu.addSeparator();
    for (int c = 0; c + 1 < outputs; c += 2)
        menu.addItem (route::name (route::stereo (c)), true, current == route::stereo (c), [choose, c] { choose (route::stereo (c)); });
    return menu;
}

class VSView : public juce::Component,
               private juce::ListBoxModel,
               private juce::Timer
{
public:
    std::function<int()> outputCount = [] { return 2; };

    explicit VSView (Engine& e) : engine (e)
    {
        auto button = [this] (juce::TextButton& b, const juce::String& text, std::function<void()> action)
        {
            b.setButtonText (text);
            b.setWantsKeyboardFocus (false);
            b.onClick = std::move (action);
            addAndMakeVisible (b);
        };
        button (importButton, "Importar multitracks", [this] { importMenu(); });
        button (separateButton, U ("Separar uma música"), [this] { separate(); });
        button (removeButton, U ("Remover música"), [this] { removeSong(); });
        button (playButton, U ("▶ Tocar"), [this] { toggle(); });
        button (stopButton, U ("■ Voltar ao início"), [this] { engine.multitrack.stop(); engine.multitrack.seek (0); });

        songList.setModel (this);
        songList.setRowHeight (34);
        songList.setWantsKeyboardFocus (false);
        addAndMakeVisible (songList);

        seek.setSliderStyle (juce::Slider::LinearBar);
        seek.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        seek.onValueChange = [this] { engine.multitrack.seek (seek.getValue()); };
        seek.setWantsKeyboardFocus (false);
        seek.setColour (juce::Slider::textBoxOutlineColourId, colours::line.brighter (0.3f));
        addAndMakeVisible (seek);

        view.setViewedComponent (&trackArea, false);
        view.setScrollBarsShown (false, true);
        addAndMakeVisible (view);
        startTimerHz (15);
    }

    ~VSView() override { songList.setModel (nullptr); }

    // Chamar sempre que o concerto for trocado, antes de usar a tela.
    void refresh()
    {
        lanes.clear();
        songList.updateContent();
        auto* song = engine.multitrack.song();
        if (song != nullptr)
            for (auto& info : song->tracks)
                trackArea.addAndMakeVisible (lanes.add (new Lane (*this, *info)));
        layoutLanes();
        const int index = songIndex (song);
        if (index >= 0) songList.selectRow (index);
        repaint();
    }

    void select (int index)
    {
        auto& songs = engine.concert->songs;
        if (! juce::isPositiveAndBelow (index, (int) songs.size())) return;
        lanes.clear();
        const auto failed = engine.multitrack.load (*songs[(size_t) index]);
        message = failed.isEmpty() ? juce::String() : U ("Faixas não encontradas: ") + failed.joinIntoString (", ");
        refresh();
    }

    void toggle()
    {
        if (engine.multitrack.isPlaying()) engine.multitrack.stop();
        else engine.multitrack.play();
    }

    // Cria uma música com os arquivos dados.
    void addSong (const juce::String& name, const juce::Array<juce::File>& files)
    {
        auto song = std::make_unique<Song>();
        song->name = name;
        auto sorted = files;
        sorted.sort();
        for (auto& f : sorted)
        {
            if (! f.hasFileExtension ("wav;aif;aiff;mp3;flac;ogg;m4a") || f.getFileName().startsWithChar ('.')) continue;
            auto info = std::make_unique<TrackInfo>();
            info->name = f.getFileNameWithoutExtension();
            info->file = f.getFullPathName();
            song->tracks.push_back (std::move (info));
        }
        if (song->tracks.empty())
        {
            message = U ("Nenhum arquivo de áudio encontrado.");
            repaint();
            return;
        }
        engine.concert->songs.push_back (std::move (song));
        select ((int) engine.concert->songs.size() - 1);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (colours::background);
        g.setColour (colours::panel);
        g.fillRect (0, 0, 260, getHeight());
        auto header = getLocalBounds().withTrimmedLeft (276).withTrimmedRight (16).removeFromTop (56);
        auto* song = engine.multitrack.song();
        g.setColour (colours::text);
        g.setFont (font (30.0f, true));
        g.drawText (song != nullptr ? song->name : U ("VS — importe uma música"), header, juce::Justification::centredLeft);
        auto clock = [] (double s) { return juce::String ((int) s / 60) + ":" + juce::String ((int) s % 60).paddedLeft ('0', 2); };
        g.setFont (font (22.0f, true));
        g.drawText (clock (engine.multitrack.getPosition()) + " / " + clock (engine.multitrack.getLength()),
                    header, juce::Justification::centredRight);
        g.setColour (colours::amber);
        g.setFont (font (13.0f));
        g.drawText (message, 276, 128, getWidth() - 290, 18, juce::Justification::left);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto side = area.removeFromLeft (260).reduced (8);
        importButton.setBounds (side.removeFromTop (30));
        removeButton.setBounds (side.removeFromBottom (28));
        side.removeFromTop (6);
        separateButton.setBounds (side.removeFromTop (30));
        side.removeFromTop (8);
        side.removeFromBottom (8);
        songList.setBounds (side);

        area.reduce (16, 0);
        area.removeFromTop (56);
        auto transport = area.removeFromTop (36);
        playButton.setBounds (transport.removeFromLeft (120));
        transport.removeFromLeft (8);
        stopButton.setBounds (transport.removeFromLeft (160));
        transport.removeFromLeft (12);
        seek.setBounds (transport.reduced (0, 6));
        area.removeFromTop (58);
        area.removeFromBottom (10);
        view.setBounds (area);
        layoutLanes();
    }

private:
    struct Lane : juce::Component
    {
        static constexpr int width = 112;

        Lane (VSView& v, TrackInfo& t) : owner (v), info (t)
        {
            gain.setSliderStyle (juce::Slider::LinearVertical);
            gain.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 64, 18);
            gain.setRange (-60.0, 12.0, 0.1);
            gain.setSkewFactorFromMidPoint (-12.0);
            gain.setDoubleClickReturnValue (true, 0.0);
            gain.setValue (info.gainDb, juce::dontSendNotification);
            gain.onValueChange = [this] { info.gainDb = (float) gain.getValue(); };
            for (auto* b : { &mute, &solo })
            {
                b->setClickingTogglesState (true);
                b->setWantsKeyboardFocus (false);
            }
            mute.setColour (juce::TextButton::buttonOnColourId, colours::red);
            solo.setColour (juce::TextButton::buttonOnColourId, colours::amber);
            mute.setToggleState (info.mute, juce::dontSendNotification);
            solo.setToggleState (info.solo, juce::dontSendNotification);
            mute.onClick = [this] { info.mute = mute.getToggleState(); };
            solo.onClick = [this] { info.solo = solo.getToggleState(); };
            output.setButtonText (route::name (info.output));
            output.setTooltip (U ("Saída de áudio desta faixa"));
            output.setWantsKeyboardFocus (false);
            output.onClick = [this]
            {
                juce::Component::SafePointer<Lane> safe (this);
                outputMenu (info.output, owner.outputCount(), [safe] (int r)
                {
                    if (safe == nullptr) return;
                    safe->info.output = r;
                    safe->output.setButtonText (route::name (r));
                }).showMenuAsync (juce::PopupMenu::Options().withTargetComponent (output));
            };
            for (juce::Component* c : { (juce::Component*) &gain, (juce::Component*) &mute,
                                        (juce::Component*) &solo, (juce::Component*) &output })
                addAndMakeVisible (c);
        }

        void paint (juce::Graphics& g) override
        {
            g.setColour (colours::panel);
            g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (2.0f), 7.0f);
            g.setColour (colours::text);
            g.setFont (font (13.0f, true));
            g.drawFittedText (info.name, 6, 6, getWidth() - 12, 34, juce::Justification::centred, 2);
            g.setColour (colours::display);
            g.fillRect (meter);
            const float db = juce::Decibels::gainToDecibels (info.peak.load(), -60.0f);
            auto level = meter.toFloat();
            g.setColour (db > -1.0f ? colours::red : colours::green);
            g.fillRect (level.removeFromBottom (level.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f)));
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced (8);
            area.removeFromTop (36);
            output.setBounds (area.removeFromBottom (24));
            area.removeFromBottom (6);
            auto buttons = area.removeFromBottom (24);
            mute.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2).reduced (2, 0));
            solo.setBounds (buttons.reduced (2, 0));
            area.removeFromBottom (6);
            meter = area.removeFromRight (9).withTrimmedBottom (20);
            gain.setBounds (area);
        }

        VSView& owner;
        TrackInfo& info;
        juce::Slider gain;
        juce::TextButton mute { "M" }, solo { "S" }, output;
        juce::Rectangle<int> meter;
    };

    int songIndex (const Song* song) const
    {
        auto& songs = engine.concert->songs;
        for (int i = 0; i < (int) songs.size(); ++i)
            if (songs[(size_t) i].get() == song) return i;
        return -1;
    }

    int getNumRows() override { return (int) engine.concert->songs.size(); }

    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, getNumRows())) return;
        if (selected) g.fillAll (colours::accent.withAlpha (0.85f));
        g.setColour (selected ? juce::Colours::white : colours::text);
        g.setFont (font (15.0f, selected));
        g.drawText (juce::String (row + 1) + "   " + engine.concert->songs[(size_t) row]->name, 10, 0, w - 16, h,
                    juce::Justification::centredLeft);
    }

    void listBoxItemClicked (int row, const juce::MouseEvent&) override
    {
        auto& songs = engine.concert->songs;
        if (juce::isPositiveAndBelow (row, (int) songs.size()) && songs[(size_t) row].get() != engine.multitrack.song())
            select (row);
    }

    void layoutLanes()
    {
        const int height = juce::jmax (100, view.getHeight() - view.getScrollBarThickness());
        trackArea.setSize (juce::jmax (1, lanes.size() * Lane::width), height);
        for (int i = 0; i < lanes.size(); ++i)
            lanes[i]->setBounds (i * Lane::width, 0, Lane::width, height);
    }

    void importMenu()
    {
        juce::PopupMenu menu;
        menu.addItem (U ("Escolher os arquivos das faixas…"), [this] { choose (0); });
        menu.addItem (U ("Escolher uma pasta…"), [this] { choose (1); });
        menu.addItem (U ("Abrir um arquivo .zip…"), [this] { choose (2); });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (importButton));
    }

    void choose (int kind)
    {
        chooser = std::make_unique<juce::FileChooser> ("Importar multitracks",
            juce::File::getSpecialLocation (juce::File::userMusicDirectory),
            kind == 2 ? "*.zip" : kind == 0 ? "*.wav;*.aif;*.aiff;*.mp3;*.flac;*.ogg;*.m4a" : "");
        int flags = juce::FileBrowserComponent::openMode;
        flags |= kind == 1 ? juce::FileBrowserComponent::canSelectDirectories : juce::FileBrowserComponent::canSelectFiles;
        if (kind == 0) flags |= juce::FileBrowserComponent::canSelectMultipleItems;
        juce::Component::SafePointer<VSView> safe (this);
        chooser->launchAsync (flags, [safe, kind] (const juce::FileChooser& c)
        {
            if (safe == nullptr || c.getResults().isEmpty()) return;
            const auto first = c.getResults().getFirst();
            if (kind == 0)
                safe->addSong (first.getParentDirectory().getFileName(), c.getResults());
            else if (kind == 1)
                safe->addSong (first.getFileName(), first.findChildFiles (juce::File::findFiles, true));
            else
                safe->importZip (first);
        });
    }

    void importZip (const juce::File& archive)
    {
        const auto target = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                                .getChildFile ("Classic Live").getChildFile ("VS")
                                .getChildFile (archive.getFileNameWithoutExtension()).getNonexistentSibling();
        juce::ZipFile zip (archive);
        if (target.createDirectory().failed() || zip.uncompressTo (target).failed())
        {
            message = U ("Não foi possível abrir o .zip.");
            repaint();
            return;
        }
        addSong (archive.getFileNameWithoutExtension(), target.findChildFiles (juce::File::findFiles, true));
    }

    void removeSong()
    {
        auto& songs = engine.concert->songs;
        const int index = songIndex (engine.multitrack.song());
        if (index < 0) return;
        lanes.clear();
        engine.multitrack.unload();
        songs.erase (songs.begin() + index);
        refresh();
    }

    // ---- separação de uma música em voz, bateria, baixo e outros ----
    void separate()
    {
        if (job != nullptr)   // o mesmo botão cancela
        {
            job.reset();
            message = U ("Separação cancelada.");
            separateButton.setButtonText (U ("Separar uma música"));
            repaint();
            return;
        }
        if (stems::installed (Host::dataFolder())) { chooseSong(); return; }

        juce::Component::SafePointer<VSView> safe (this);
        juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                          .withTitle (U ("Baixar o modelo de separação?"))
                                          .withMessage (U ("Na primeira vez é preciso baixar o modelo (")
                                                       + (stems::gpuEngine() != juce::File() ? "160" : "84")
                                                       + U (" MB) de huggingface.co. Depois a separação funciona sem internet."))
                                          .withButton ("Baixar")
                                          .withButton ("Cancelar")
                                          .withAssociatedComponent (this),
                                      [safe] (int result) { if (safe != nullptr && result == 1) safe->chooseSong(); });
    }

    void chooseSong()
    {
        chooser = std::make_unique<juce::FileChooser> (U ("Escolher a música"),
            juce::File::getSpecialLocation (juce::File::userMusicDirectory), "*.wav;*.aif;*.aiff;*.mp3;*.flac;*.ogg;*.m4a");
        juce::Component::SafePointer<VSView> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe] (const juce::FileChooser& c)
        {
            if (safe == nullptr || ! c.getResult().existsAsFile() || safe->job != nullptr) return;
            const auto song = c.getResult();
            const auto folder = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                                    .getChildFile ("Classic Live").getChildFile ("VS")
                                    .getChildFile (song.getFileNameWithoutExtension()).getNonexistentSibling();
            safe->job = std::make_unique<stems::Job> (song, folder, stems::modelFor (Host::dataFolder()));
            safe->job->startThread (juce::Thread::Priority::low);
        });
    }

    void followJob()
    {
        if (job == nullptr) return;
        if (! job->finished)
        {
            separateButton.setButtonText (U ("Cancelar separação"));
            message = (job->downloading ? U ("Baixando o modelo… ") : U ("Separando ") + job->input.getFileName() + U ("… "))
                      + (job->percent < 0 ? juce::String() : juce::String (job->percent.load()) + "%");
            repaint();
            return;
        }
        const auto done = std::move (job);
        separateButton.setButtonText (U ("Separar uma música"));
        if (done->succeeded)
        {
            message.clear();
            addSong (done->input.getFileNameWithoutExtension(), done->folder.findChildFiles (juce::File::findFiles, false, "*.wav"));
        }
        else
            message = U ("Não foi possível separar esta música.");
        repaint();
    }

    void timerCallback() override
    {
        followJob();
        if (! isShowing()) return;
        playButton.setButtonText (engine.multitrack.isPlaying() ? U ("❚❚ Pausar") : U ("▶ Tocar"));
        seek.setRange (0.0, juce::jmax (1.0, engine.multitrack.getLength()), 0.01);
        if (! seek.isMouseButtonDown())
            seek.setValue (engine.multitrack.getPosition(), juce::dontSendNotification);
        for (auto* lane : lanes) lane->repaint();
        repaint (0, 0, getWidth(), 60);
    }

    Engine& engine;
    juce::TextButton importButton, separateButton, removeButton, playButton, stopButton;
    juce::ListBox songList;
    juce::Slider seek;
    juce::Viewport view;
    juce::Component trackArea;
    juce::OwnedArray<Lane> lanes;
    juce::String message;
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<stems::Job> job;
};
} // namespace cl
