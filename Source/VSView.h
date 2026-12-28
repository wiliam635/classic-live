#pragma once
// Tela do modo VS: lista de músicas, transporte e faixas.
#include "Engine.h"
#include "Theme.h"
#include "Host.h"
#include "Stems.h"
#include "Midi.h"
#include "Beats.h"
#include "Click.h"

namespace cl
{
inline juce::PopupMenu outputMenu (int current, int outputs, std::function<void (int)> choose)
{
    juce::PopupMenu menu;
    for (const int r : { route::main, route::left, route::right })
        menu.addItem (route::name (r), true, current == r, [choose, r] { choose (r); });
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
    std::function<void (juce::Component&)> onRollMenu;
    std::function<void (Eq&, const juce::String&)> onEq;
    std::function<void()> onRemoving;       // antes de apagar faixa ou música (fecha o EQ aberto)   // abre a lista de canais para o piano roll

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

        formats.registerBasicFormats();
        button (halfButton, U ("÷2"), [this] { changeBeats (0); });
        button (doubleButton, U ("×2"), [this] { changeBeats (1); });
        button (detectButton, "Detectar BPM", [this] { changeBeats (2); });
        button (clickTrackButton, U ("Gerar click"), [this] { requestClick(); });
        clickTrackButton.setTooltip (U ("Cria uma faixa de click nas batidas da música; escolha a saída dela (Master, L ou R)"));
        button (accentButton, U ("Tempo 1 ▸"), [this] { moveAccent(); });
        accentButton.setTooltip (U ("Se o acento do click caiu no tempo errado, avance um tempo"));
        button (rollButton, U ("Sequenciador ▾"), [this] { if (onRollMenu) onRollMenu (rollButton); });
        rollButton.setTooltip (U ("Escreve uma sequência de notas para um instrumento, em sincronia com a música (entra no próximo compasso)"));
        halfButton.setTooltip (U ("O BPM saiu o dobro do certo"));
        doubleButton.setTooltip (U ("O BPM saiu a metade do certo"));
        playButton.target = "play";
        stopButton.target = "vsstop";
        addAndMakeVisible (ruler);
        view.setViewedComponent (&trackArea, false);
        view.setScrollBarsShown (true, false);
        addAndMakeVisible (view);
        startTimerHz (20);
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
            {
                static const juce::uint32 palette[] { 0xffe0278f, 0xff7a28dc, 0xff0663e6, 0xff02b894,
                                                      0xff54a81f, 0xffe27a12, 0xffc93a3a };
                const juce::Colour colour (palette[(size_t) lanes.size() % std::size (palette)]);
                trackArea.addAndMakeVisible (lanes.add (new Lane (*this, *info, colour, lanes.size())));
            }
        layoutLanes();
        // músicas ainda sem batidas são analisadas assim que abertas
        if (song != beatSong)
        {
            beatJob.reset();
            beatSong = song;
            if (song != nullptr && song->beats.empty()) detectBeats();
        }
        const int index = songIndex (song);
        if (index >= 0) songList.selectRow (index);
        repaint();
    }

    void select (int index)
    {
        auto& songs = engine.concert->songs;
        if (! juce::isPositiveAndBelow (index, (int) songs.size())) return;
        lanes.clear();
        beatJob.reset();
        beatSong = nullptr;
        const auto failed = engine.multitrack.load (*songs[(size_t) index]);
        message = failed.isEmpty() ? juce::String() : U ("Faixas não encontradas: ") + failed.joinIntoString (", ");
        refresh();
    }

    void toggle()
    {
        if (engine.multitrack.isPlaying()) engine.multitrack.stop();
        else engine.multitrack.play();
    }

    // As ondas são lidas em segundo plano; usado pela captura de tela.
    bool waveformsReady() const
    {
        for (auto* lane : lanes)
            if (lane->thumbnail.getTotalLength() > 0 && ! lane->thumbnail.isFullyLoaded()) return false;
        return true;
    }

    // Cria uma música com os arquivos dados.
    void addSong (const juce::String& name, const juce::Array<juce::File>& files, bool sortByName = true)
    {
        auto song = std::make_unique<Song>();
        song->name = name;
        auto sorted = files;
        if (sortByName) sorted.sort();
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
        g.drawText (song != nullptr ? song->name : U ("Mixer — importe uma música"), header, juce::Justification::centredLeft);
        auto clock = [] (double s) { return juce::String ((int) s / 60) + ":" + juce::String ((int) s % 60).paddedLeft ('0', 2); };
        g.setFont (font (22.0f, true));
        g.drawText (clock (engine.multitrack.getPosition()) + " / " + clock (engine.multitrack.getLength()),
                    header, juce::Justification::centredRight);
        if (song != nullptr)
        {
            const double bpm = beats::bpmAt (song->beats, engine.multitrack.getPosition());
            g.setColour (colours::text);
            g.setFont (font (20.0f, true));
            g.drawText (beatJob != nullptr ? U ("BPM…") : bpm > 0 ? juce::String (bpm, 1) + " BPM" : U ("BPM —"),
                        stopButton.getRight() + 12, stopButton.getY(), 134, stopButton.getHeight(), juce::Justification::centredLeft);
        }
        g.setColour (colours::amber);
        g.setFont (font (13.0f));
        g.drawText (message, 276, 94, getWidth() - 290, 18, juce::Justification::left);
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
        transport.removeFromLeft (150);   // BPM
        halfButton.setBounds (transport.removeFromLeft (40));
        transport.removeFromLeft (4);
        doubleButton.setBounds (transport.removeFromLeft (40));
        transport.removeFromLeft (8);
        detectButton.setBounds (transport.removeFromLeft (120));
        transport.removeFromLeft (8);
        clickTrackButton.setBounds (transport.removeFromLeft (100));
        transport.removeFromLeft (4);
        accentButton.setBounds (transport.removeFromLeft (90));
        transport.removeFromLeft (8);
        rollButton.setBounds (transport.removeFromLeft (130));
        area.removeFromTop (22);
        auto top = area.removeFromTop (24);
        area.removeFromBottom (10);
        view.setBounds (area);
        ruler.setBounds (top.withTrimmedLeft (Lane::meterWidth).withTrimmedRight (Lane::panelWidth + view.getScrollBarThickness()));
        layoutLanes();
    }

private:
    // Posição do cursor em pixels numa faixa de tempo que começa em `left` e tem `width`.
    int playheadX (int left, int width) const
    {
        const double length = engine.multitrack.getLength();
        return left + (length > 0 ? juce::roundToInt (engine.multitrack.getPosition() / length * width) : 0);
    }

    void seekTo (int x, int width)
    {
        if (width > 0)
            engine.multitrack.seek (engine.multitrack.getLength() * juce::jlimit (0.0, 1.0, x / (double) width));
    }

    static juce::String clockText (double s)
    {
        return juce::String ((int) s / 60) + ":" + juce::String ((int) s % 60).paddedLeft ('0', 2);
    }

    // Régua de tempo: clicar ou arrastar muda a posição.
    struct Ruler : juce::Component
    {
        explicit Ruler (VSView& v) : owner (v) {}

        void paint (juce::Graphics& g) override
        {
            g.fillAll (colours::display);
            const double length = owner.engine.multitrack.getLength();
            if (length <= 0) return;
            double step = 1.0;
            for (double candidate : { 1.0, 5.0, 10.0, 15.0, 30.0, 60.0, 120.0, 300.0, 600.0 })
            {
                step = candidate;
                if (candidate / length * getWidth() >= 55.0) break;
            }
            g.setFont (font (11.0f));
            for (double t = 0; t < length; t += step)
            {
                const int x = juce::roundToInt (t / length * getWidth());
                g.setColour (colours::line.brighter (0.3f));
                g.fillRect (x, 12, 1, getHeight() - 12);
                g.setColour (colours::dim);
                g.drawText (clockText (t), x + 3, 2, 48, 14, juce::Justification::left);
            }
            if (auto* song = owner.engine.multitrack.song())
                if (! song->beats.empty() && getWidth() / (double) song->beats.size() >= 3.0)
                {
                    g.setColour (colours::accent.withAlpha (0.8f));
                    for (double beat : song->beats)
                        g.fillRect (juce::roundToInt (beat / length * getWidth()), getHeight() - 5, 1, 5);
                }
            g.setColour (colours::amber);
            g.fillRect (owner.playheadX (0, getWidth()) - 1, 0, 2, getHeight());
        }

        void mouseDown (const juce::MouseEvent& e) override { owner.seekTo (e.x, getWidth()); owner.moveCursor(); }
        void mouseDrag (const juce::MouseEvent& e) override { mouseDown (e); }

        VSView& owner;
    };

    // Uma linha da linha do tempo: medidor, bloco colorido com a onda e, à direita, o canal.
    struct Lane : juce::Component
    {
        static constexpr int meterWidth = 40, panelWidth = 196, minHeight = 110, maxHeight = 150;

        Lane (VSView& v, TrackInfo& t, juce::Colour c, int index)
            : owner (v), info (t), colour (c), thumbnail (256, v.formats, v.cache)
        {
            gain.target = "vsvol" + juce::String (index);
            mute.target = "vsmute" + juce::String (index);
            solo.target = "vssolo" + juce::String (index);
            thumbnail.setSource (new juce::FileInputSource (juce::File (info.file)));
            gain.setSliderStyle (juce::Slider::LinearVertical);
            gain.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            gain.setPopupDisplayEnabled (true, false, &v);
            gain.setTooltip (U ("Volume (duplo clique volta a 0 dB)"));
            gain.setTextValueSuffix (" dB");
            gain.setRange (-60.0, 12.0, 0.1);
            gain.setSkewFactorFromMidPoint (-12.0);
            gain.setDoubleClickReturnValue (true, 0.0);
            gain.setValue (info.gainDb, juce::dontSendNotification);
            gain.setScrollWheelEnabled (false);   // a roda rola as faixas
            gain.onValueChange = [this] { info.gainDb = (float) gain.getValue(); repaint (dbText); };
            for (auto* b : { &mute, &solo })
            {
                b->setClickingTogglesState (true);
                b->setWantsKeyboardFocus (false);
            }
            mute.setColour (juce::TextButton::buttonOnColourId, colours::red);
            solo.setColour (juce::TextButton::buttonOnColourId, colours::amber);
            mute.setToggleState (info.mute, juce::dontSendNotification);
            solo.setToggleState (info.solo, juce::dontSendNotification);
            mute.onClick = [this] { info.mute = mute.getToggleState(); owner.repaintLanes(); };
            solo.onClick = [this] { info.solo = solo.getToggleState(); owner.repaintLanes(); };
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
            remove.setTooltip (U ("Excluir esta faixa da música"));
            remove.setWantsKeyboardFocus (false);
            remove.setColour (juce::TextButton::buttonColourId, colours::red.darker (0.6f));
            remove.onClick = [this] { owner.askRemoveTrack (info); };
            equalizer.setTooltip (U ("Equalizador desta faixa"));
            equalizer.setWantsKeyboardFocus (false);
            equalizer.setColour (juce::TextButton::buttonColourId, info.eq.active() ? colours::accent.darker (0.4f) : colours::raised);
            equalizer.onClick = [this] { if (owner.onEq) owner.onEq (info.eq, info.name); };
            addAndMakeVisible (equalizer);
            for (juce::Component* child : { (juce::Component*) &gain, (juce::Component*) &mute, (juce::Component*) &solo,
                                            (juce::Component*) &remove, (juce::Component*) &output })
                addAndMakeVisible (child);
        }

        juce::Rectangle<int> wave() const
        {
            return getLocalBounds().withTrimmedLeft (meterWidth).withTrimmedRight (panelWidth).withTrimmedBottom (3);
        }
        juce::Rectangle<int> meters() const { return { 4, 3, meterWidth - 10, getHeight() - 9 }; }

        bool audible() const
        {
            bool anySolo = false;
            for (auto* lane : owner.lanes) anySolo = anySolo || lane->info.solo;
            return ! info.mute && (! anySolo || info.solo);
        }

        void paint (juce::Graphics& g) override
        {
            auto bars = meters();
            for (const float peak : { info.peak.load(), info.peakRight.load() })
            {
                auto bar = bars.removeFromLeft (meterWidth / 2 - 7).toFloat();
                bars.removeFromLeft (4);
                g.setColour (colours::display);
                g.fillRect (bar);
                const float db = juce::Decibels::gainToDecibels (peak, -60.0f);
                g.setColour (db > -1.0f ? colours::red : db > -12.0f ? colours::amber : colours::green);
                g.fillRect (bar.removeFromBottom (bar.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f)));
            }

            const auto area = wave();
            const bool on = audible();
            g.setColour (on ? colour : colour.withSaturation (0.12f).darker (0.5f));
            g.fillRect (area);
            const double length = owner.engine.multitrack.getLength();
            g.setColour (juce::Colours::black.withAlpha (0.72f));
            if (thumbnail.getTotalLength() > 0 && length > 0)
                thumbnail.drawChannel (g, area.reduced (0, 6), 0.0, length, 0, 1.0f);
            g.setColour (juce::Colours::white.withAlpha (0.88f));
            g.setFont (font (22.0f));
            g.drawText (info.name, area.reduced (8, 3).removeFromTop (26), juce::Justification::centredRight);
            g.setColour (juce::Colours::white);
            g.fillRect (owner.playheadX (area.getX(), area.getWidth()) - 1, 0, 2, area.getHeight());

            g.setColour (colours::panel);
            g.fillRect (getLocalBounds().removeFromRight (panelWidth - 3).withTrimmedBottom (3));
            drawFaderScale (g, gain, scale);
            g.setColour (colours::text);
            g.setFont (font (12.0f));
            g.drawText (juce::String (info.gainDb.load(), 1) + " dB", dbText, juce::Justification::centred);
        }

        void resized() override
        {
            auto panel = getLocalBounds().removeFromRight (panelWidth - 3).withTrimmedBottom (3).reduced (6, 4);
            auto faderColumn = panel.removeFromLeft (40);
            scale = panel.removeFromLeft (24);
            gain.setBounds (faderColumn);
            panel.removeFromLeft (4);
            dbText = panel.withHeight (18).withY (panel.getBottom() - 18);
            panel = panel.withSizeKeepingCentre (panel.getWidth(), 50);
            auto top = panel.removeFromTop (23);
            const int third = top.getWidth() / 3;
            mute.setBounds (top.removeFromLeft (third).reduced (1, 0));
            solo.setBounds (top.removeFromLeft (third).reduced (1, 0));
            remove.setBounds (top.reduced (1, 0));
            panel.removeFromTop (4);
            auto last = panel.removeFromTop (22);
            equalizer.setBounds (last.removeFromLeft (32));
            last.removeFromLeft (3);
            output.setBounds (last);
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (wave().contains (e.getMouseDownPosition())) { owner.seekTo (e.x - meterWidth, wave().getWidth()); owner.moveCursor(); }
        }
        void mouseDrag (const juce::MouseEvent& e) override { mouseDown (e); }

        VSView& owner;
        TrackInfo& info;
        const juce::Colour colour;
        juce::AudioThumbnail thumbnail;
        Assignable<juce::Slider> gain;
        Assignable<juce::TextButton> mute { "M" }, solo { "S" };
        juce::TextButton output, remove { U ("✕") }, equalizer { "EQ" };
        juce::Rectangle<int> scale, dbText;
        int cursor = 0;
    };

    void repaintLanes() { for (auto* lane : lanes) lane->repaint(); }

    // Tira a faixa da música (o arquivo de áudio continua no disco).
    void askRemoveTrack (TrackInfo& info)
    {
        juce::Component::SafePointer<VSView> safe (this);
        auto* target = &info;
        juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                          .withTitle (U ("Excluir a faixa ") + info.name + "?")
                                          .withMessage (U ("Ela sai desta música; o arquivo de áudio não é apagado."))
                                          .withButton ("Excluir")
                                          .withButton ("Cancelar")
                                          .withAssociatedComponent (this),
                                      [safe, target] (int result) { if (safe != nullptr && result == 1) safe->removeTrack (target); });
    }

    void removeTrack (TrackInfo* target)
    {
        auto* song = engine.multitrack.song();
        if (song == nullptr) return;
        auto& tracks = song->tracks;
        const auto it = std::find_if (tracks.begin(), tracks.end(), [target] (auto& t) { return t.get() == target; });
        if (it == tracks.end()) return;
        const double position = engine.multitrack.getPosition();
        const bool wasPlaying = engine.multitrack.isPlaying();
        const auto beatsKept = song->beats;
        lanes.clear();
        engine.multitrack.unload();   // o player guarda ponteiros para as faixas
        if (onRemoving) onRemoving();
        tracks.erase (it);
        const int index = songIndex (song);
        select (index);
        engine.multitrack.setBeats (beatsKept);
        engine.multitrack.seek (position);
        if (wasPlaying) engine.multitrack.play();
    }

    // Redesenha só onde o cursor estava e onde passou a estar, e os medidores.
    void moveCursor()
    {
        for (auto* lane : lanes)
        {
            const auto area = lane->wave();
            const int x = playheadX (area.getX(), area.getWidth());
            if (x != lane->cursor)
            {
                lane->repaint (lane->cursor - 2, 0, 4, lane->getHeight());
                lane->repaint (x - 2, 0, 4, lane->getHeight());
                lane->cursor = x;
            }
            if (! lane->thumbnail.isFullyLoaded()) lane->repaint (area);
            lane->repaint (lane->meters());
            // acompanha o que um MIDI CC tenha mudado
            if (! lane->gain.isMouseButtonDown() && lane->gain.getValue() != lane->info.gainDb)
            {
                lane->gain.setValue (lane->info.gainDb, juce::dontSendNotification);
                lane->repaint (lane->dbText);
            }
            if (lane->mute.getToggleState() != lane->info.mute || lane->solo.getToggleState() != lane->info.solo)
            {
                lane->mute.setToggleState (lane->info.mute, juce::dontSendNotification);
                lane->solo.setToggleState (lane->info.solo, juce::dontSendNotification);
                repaintLanes();
            }
        }
        ruler.repaint();
    }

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
        const int width = juce::jmax (Lane::meterWidth + Lane::panelWidth + 100, view.getWidth() - view.getScrollBarThickness());
        const int height = juce::jlimit (Lane::minHeight, Lane::maxHeight, view.getHeight() / juce::jmax (1, lanes.size()));
        trackArea.setSize (width, juce::jmax (1, lanes.size() * height));
        for (int i = 0; i < lanes.size(); ++i)
            lanes[i]->setBounds (0, i * height, width, height);
        ruler.repaint();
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
        beatJob.reset();
        beatSong = nullptr;
        engine.multitrack.unload();
        wantClick = nullptr;
        if (onRemoving) onRemoving();
        songs.erase (songs.begin() + index);
        refresh();
    }

    // ---- click ----
    static bool hasClickTrack (const Song& song)
    {
        for (auto& t : song.tracks)
            if (t->click) return true;
        return false;
    }

    void requestClick()
    {
        auto* song = engine.multitrack.song();
        if (song == nullptr) return;
        if (! song->beats.empty()) { makeClick(); return; }
        wantClick = song;
        if (beatJob == nullptr) detectBeats();
    }

    void moveAccent()
    {
        auto* song = engine.multitrack.song();
        if (song == nullptr) return;
        engine.multitrack.setAccentShift ((song->accentShift + 1) % juce::jmax (1, engine.beatsPerBar.load()));
        if (hasClickTrack (*song)) makeClick();
        else message = U ("Primeiro tempo do compasso avançado.");
        repaint();
    }

    // Grava (ou regrava) a faixa "Click" da música carregada e recarrega a música no mesmo ponto.
    void makeClick()
    {
        auto* song = engine.multitrack.song();
        if (song == nullptr || song->beats.empty() || song->tracks.empty()) return;
        wantClick = nullptr;
        const int index = songIndex (song);
        const double position = engine.multitrack.getPosition(), length = engine.multitrack.getLength();
        const bool wasPlaying = engine.multitrack.isPlaying();
        TrackInfo* click = nullptr;
        for (auto& t : song->tracks)
            if (t->click) click = t.get();
        const auto file = click != nullptr
            ? juce::File (click->file)
            : juce::File (song->tracks.front()->file).getSiblingFile ("Click.wav").getNonexistentSibling();

        lanes.clear();
        cache.clear();
        engine.multitrack.unload();   // solta o arquivo antes de regravar
        const bool ok = writeClickTrack (file, song->beats, engine.beatsPerBar.load(), song->accentShift, length);
        if (ok && click == nullptr)
        {
            auto info = std::make_unique<TrackInfo>();
            info->name = "Click";
            info->file = file.getFullPathName();
            info->click = true;
            info->output = engine.clickOutput.load();
            song->tracks.push_back (std::move (info));
        }
        select (index);
        engine.multitrack.seek (position);
        if (wasPlaying) engine.multitrack.play();
        message = ok ? U ("Faixa de click pronta. Escolha a saída dela no botão da faixa.")
                     : U ("Não consegui gravar o click na pasta da música.");
        repaint();
    }

    // ---- batidas ----
    void detectBeats()
    {
        auto* song = engine.multitrack.song();
        if (song == nullptr) return;
        juce::StringArray names, paths;
        bool hasClick = false;
        for (auto& track : song->tracks)
        {
            if (track->click) continue;   // o click gerado não serve para achar o BPM
            names.add (track->name);
            paths.add (track->file);
            hasClick = hasClick || track->name.containsIgnoreCase ("click");
        }
        const auto model = beats::modelFolder (Host::dataFolder());
        auto start = [this, names, paths, model] (bool useModel, bool download)
        {
            beatJob = std::make_unique<beats::Job> (names, paths, useModel ? model : juce::File(), download);
            beatWanted = useModel;
            beatJob->startThread (juce::Thread::Priority::low);
            repaint();
        };
        if (hasClick || ! beats::runtimeAvailable() || beats::modelInstalled (model)) { start (! hasClick, false); return; }
        if (beatModelDeclined || beatAsking) { start (false, false); return; }

        beatAsking = true;
        juce::Component::SafePointer<VSView> safe (this);
        const auto* asked = song;
        juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                          .withTitle (U ("Baixar o modelo de BPM?"))
                                          .withMessage (U ("Para achar o BPM com precisão, inclusive nos trechos sem bateria, o Classic Live usa o "
                                                           "modelo Beat This!. Na primeira vez é preciso baixá-lo (190 MB) de huggingface.co. "
                                                           "Depois funciona sem internet."))
                                          .withButton ("Baixar")
                                          .withButton (U ("Agora não"))
                                          .withAssociatedComponent (getParentComponent()),
                                      [safe, start, asked] (int result)
        {
            if (safe == nullptr) return;
            safe->beatAsking = false;
            safe->beatModelDeclined = result != 1;
            if (safe->engine.multitrack.song() == asked && safe->beatJob == nullptr) start (result == 1, result == 1);
        });
    }

    void changeBeats (int kind)   // 0 = metade, 1 = dobro, 2 = detectar de novo
    {
        auto* song = engine.multitrack.song();
        if (song == nullptr) return;
        if (kind == 2) { beatJob.reset(); detectBeats(); }
        else if (! song->beats.empty())
        {
            engine.multitrack.setBeats (kind == 0 ? beats::halved (song->beats) : beats::doubled (song->beats));
            if (hasClickTrack (*song)) makeClick();
        }
        repaint();
        ruler.repaint();
    }

    void followBeatJob()
    {
        if (beatJob == nullptr) return;
        if (! beatJob->finished)
        {
            if (beatJob->downloading)
                message = U ("Baixando o modelo de BPM… ") + juce::String (beatJob->percent.load()) + "%";
            return;
        }
        const auto done = std::move (beatJob);
        engine.multitrack.setBeats (done->result);
        if (message.startsWith (U ("Baixando o modelo de BPM"))) message.clear();
        if (done->result.empty()) message = U ("Não encontrei um pulso claro nesta música.");
        else if (beatWanted && ! done->usedModel) message = U ("O modelo de BPM não funcionou aqui; usei o detector simples.");
        if (auto* song = engine.multitrack.song())
            if (! done->result.empty() && (song == wantClick || hasClickTrack (*song))) makeClick();
        repaint();
        ruler.repaint();
    }

    // ---- separação de uma música em cinco faixas ----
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
        if (! beats::runtimeAvailable())
        {
            message = U ("A separação precisa do macOS 13.4 ou mais novo.");
            repaint();
            return;
        }
        if (stems::modelReady (stems::modelFile (Host::dataFolder()))) { chooseSong(); return; }

        juce::Component::SafePointer<VSView> safe (this);
        juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                          .withTitle (U ("Baixar o modelo de separação?"))
                                          .withMessage (U ("Na primeira vez é preciso baixar o modelo Spleeter (98 MB) de huggingface.co. "
                                                       "Depois a separação funciona sem internet. Ele separa bateria, baixo, piano, voz "
                                                       "e outros (a guitarra fica em \"Outros\")."))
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
            safe->job = std::make_unique<stems::Job> (song, folder, stems::modelFile (Host::dataFolder()));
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
            juce::Array<juce::File> files;
            for (auto* name : stemNames)
                files.add (done->folder.getChildFile (juce::String (name) + ".wav"));
            addSong (done->input.getFileNameWithoutExtension(), files, false);
            wantClick = engine.multitrack.song();   // o click sai assim que as batidas forem achadas
        }
        else
            message = U ("Não foi possível separar esta música.");
        repaint();
    }

    void timerCallback() override
    {
        followJob();
        followBeatJob();
        if (! isShowing()) return;
        playButton.setButtonText (engine.multitrack.isPlaying() ? U ("❚❚ Pausar") : U ("▶ Tocar"));
        moveCursor();
        repaint (0, 0, getWidth(), 60);
    }

    Engine& engine;
    juce::TextButton importButton, separateButton, removeButton;
    Assignable<juce::TextButton> playButton, stopButton;
    juce::ListBox songList;
    juce::AudioFormatManager formats;
    juce::AudioThumbnailCache cache { 32 };
    Ruler ruler { *this };
    juce::Viewport view;
    juce::Component trackArea;
    juce::OwnedArray<Lane> lanes;
    juce::String message;
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<stems::Job> job;
    juce::TextButton halfButton, doubleButton, detectButton, rollButton, clickTrackButton, accentButton;
    const Song* wantClick = nullptr;
    std::unique_ptr<beats::Job> beatJob;
    const Song* beatSong = nullptr;
    bool beatWanted = false, beatAsking = false, beatModelDeclined = false;
};
} // namespace cl
