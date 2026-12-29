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

// Cursor de tesoura (o sistema não tem um).
inline juce::MouseCursor scissorCursor()
{
    constexpr int size = 26;
    juce::Image image (juce::Image::ARGB, size, size, true);
    {
        juce::Graphics g (image);
        juce::Path p;   // lâminas que se cruzam no centro e os dois aros
        p.startNewSubPath (6.0f, 3.0f);
        p.lineTo (17.5f, 17.0f);
        p.startNewSubPath (20.0f, 3.0f);
        p.lineTo (8.5f, 17.0f);
        p.addEllipse (3.5f, 16.0f, 7.0f, 7.0f);
        p.addEllipse (15.5f, 16.0f, 7.0f, 7.0f);
        g.setColour (juce::Colours::black);
        g.strokePath (p, juce::PathStrokeType (4.2f));
        g.setColour (juce::Colours::white);
        g.strokePath (p, juce::PathStrokeType (2.0f));
    }
    return juce::MouseCursor (image, size / 2, size / 2);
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
        button (prevMarkButton, U ("◀"), [this] { jumpMarker (-1); });
        button (nextMarkButton, U ("▶"), [this] { jumpMarker (1); });
        button (addMarkButton, U ("+ Marcação ▾"), [this] { addMarkerMenu(); });
        prevMarkButton.target = "vsprev";
        nextMarkButton.target = "vsnext";
        prevMarkButton.setTooltip (U ("Voltar para a marcação anterior"));
        nextMarkButton.setTooltip (U ("Pular para a próxima marcação"));
        addMarkButton.setTooltip (U ("Marca o começo de uma parte no ponto onde a música está (encaixa no compasso)"));
        button (undoButton, U ("↶ Desfazer"), [this] { undo(); });
        button (cutButton, U ("Cortar trecho"), [this] { cutRange (selFrom, selTo); });
        button (repeatButton, "Repetir", [this] { repeatRange (selFrom, selTo); });
        button (silenceButton, "Silenciar", [this] { silenceSelection (true); });
        button (restoreButton, U ("Voltar som"), [this] { silenceSelection (false); });
        button (closeButton, U ("✕"), [this] { clearSelection(); });
        cutButton.setTooltip (U ("Tira o trecho selecionado de todas as faixas (os arquivos não mudam)"));
        repeatButton.setTooltip (U ("Toca o trecho selecionado mais uma vez"));
        silenceButton.setTooltip (U ("Cala o trecho só na faixa em que você arrastou"));
        button (moveTool, U ("✥ Mover"), [this] { setTool (Tool::move); });
        button (scissorTool, U ("✂ Tesoura"), [this] { setTool (Tool::scissor); });
        button (rangeTool, U ("▭ Selecionar"), [this] { setTool (Tool::range); });
        moveTool.setTooltip (U ("Clique num bloco para escolhê-lo; arraste para mudar de lugar; duplo clique corta"));
        scissorTool.setTooltip (U ("Clique numa faixa para cortá-la ali. Atalho: segure Option (Alt) + Shift e clique"));
        rangeTool.setTooltip (U ("Arraste para selecionar um trecho: cortar da música, repetir ou silenciar"));
        for (auto* b : { &moveTool, &scissorTool, &rangeTool })
            b->setColour (juce::TextButton::buttonOnColourId, colours::accent);
        moveTool.setToggleState (true, juce::dontSendNotification);
        button (splitButton, U ("✂ Cortar no cursor"), [this] { splitAtCursor(); });
        button (deleteClipButton, U ("Excluir bloco"), [this] { deleteSelectedClip(); });
        for (auto* b : { &cutButton, &repeatButton, &silenceButton, &restoreButton, &closeButton, &splitButton, &deleteClipButton })
            b->setVisible (false);
        addAndMakeVisible (sections);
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
        clearSelection();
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

    // Pula para o começo da parte anterior ou seguinte.
    void jumpMarker (int direction)
    {
        auto* song = engine.multitrack.song();
        if (song == nullptr || song->markers.empty()) return;
        const double position = engine.multitrack.getPosition();
        const int now = song->sectionAt (position);
        int target = now + direction;
        // voltar no meio de uma parte vai primeiro para o começo dela
        if (direction < 0 && now >= 0 && position - song->markers[(size_t) now].time > 1.5) target = now;
        if (target >= (int) song->markers.size()) return;
        engine.multitrack.seek (target < 0 ? 0.0 : song->markers[(size_t) target].time);
        sectionsChanged();
    }

    // tecla Delete no Mixer
    bool deleteSelection()
    {
        if (selClip >= 0) { deleteSelectedClip(); return true; }
        if (selectionActive()) { silenceSelection (true); return true; }
        return false;
    }

    void undo()
    {
        auto* song = engine.multitrack.song();
        if (song == nullptr || song != historySong || history.empty()) return;
        const auto before = history.back();
        history.pop_back();
        engine.multitrack.edit ([&before] (Song& s)
        {
            s.arrangement = before.arrangement;
            s.markers = before.markers;
            for (auto& [track, silences] : before.silences)
                for (auto& t : s.tracks)
                    if (t.get() == track) t->silences = silences;
            for (auto& [track, clips] : before.clips)
                for (auto& t : s.tracks)
                    if (t.get() == track) { t->ownClips = clips.first; t->clips = clips.second; }
        });
        message = U ("Edição desfeita.");
        clearSelection();
        sections.repaint();
        ruler.repaint();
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
            const double bpm = beats::bpmAt (song->timelineBeats(), engine.multitrack.getPosition());
            g.setColour (colours::text);
            g.setFont (font (20.0f, true));
            g.drawText (beatJob != nullptr ? U ("BPM…") : bpm > 0 ? juce::String (bpm, 1) + " BPM" : U ("BPM —"),
                        stopButton.getRight() + 12, stopButton.getY(), 134, stopButton.getHeight(), juce::Justification::centredLeft);
        }
        // onde a música está e o que vem em seguida
        const auto section = song != nullptr ? song->sectionText (engine.multitrack.getPosition(), engine.beatsPerBar.load())
                                             : juce::String();
        if (selClip >= 0 && song != nullptr && selTrack != nullptr)
        {
            const auto list = song->clipsOf (*selTrack);
            g.setColour (colours::text);
            g.setFont (font (14.0f, true));
            if (selClip < (int) list.size())
                g.drawText (selTrack->name + "  " + clockText (list[(size_t) selClip].at) + U (" – ")
                                + clockText (list[(size_t) selClip].finish()),
                            infoRow.withWidth (selectionLabelWidth), juce::Justification::centredLeft);
        }
        else if (selectionActive() && song != nullptr)
        {
            g.setColour (colours::text);
            g.setFont (font (14.0f, true));
            g.drawText (clockText (selFrom) + U (" – ") + clockText (selTo) + "  (" + song->timeUntil (selFrom, selTo, engine.beatsPerBar.load()) + ")",
                        infoRow.withWidth (selectionLabelWidth), juce::Justification::centredLeft);
        }
        else if (section.isNotEmpty() && (message.isEmpty() || engine.multitrack.isPlaying()))
        {
            const int now = song->sectionAt (engine.multitrack.getPosition());
            g.setColour (now < 0 ? colours::dim : sectionColour (song->markers[(size_t) now].name));
            g.fillRoundedRectangle ((float) infoRow.getX(), (float) infoRow.getY() + 4.0f, 6.0f, (float) infoRow.getHeight() - 8.0f, 2.0f);
            g.setColour (colours::text);
            g.setFont (font (22.0f, true));
            g.drawText (section, infoRow.withTrimmedLeft (14), juce::Justification::centredLeft);
        }
        else
        {
            g.setColour (colours::amber);
            g.setFont (font (13.0f));
            g.drawText (message, infoRow, juce::Justification::centredLeft);
        }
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
        {
            // ferramentas no meio do cabeçalho, entre o nome da música e o relógio
            juce::Rectangle<int> row (area.getRight() - 160 - 320, 14, 320, 30);
            moveTool.setBounds (row.removeFromLeft (96));
            row.removeFromLeft (4);
            scissorTool.setBounds (row.removeFromLeft (104));
            row.removeFromLeft (4);
            rangeTool.setBounds (row);
        }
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
        area.removeFromTop (4);
        infoRow = area.removeFromTop (32);
        addMarkButton.setBounds (infoRow.removeFromRight (130).reduced (0, 3));
        infoRow.removeFromRight (6);
        nextMarkButton.setBounds (infoRow.removeFromRight (36).reduced (0, 3));
        infoRow.removeFromRight (4);
        prevMarkButton.setBounds (infoRow.removeFromRight (36).reduced (0, 3));
        infoRow.removeFromRight (8);
        undoButton.setBounds (infoRow.removeFromRight (100).reduced (0, 3));
        infoRow.removeFromRight (10);
        {
            auto tools = infoRow;
            selectionLabelWidth = juce::jmin (170, tools.getWidth() / 4);
            tools.removeFromLeft (selectionLabelWidth);
            closeButton.setBounds (tools.removeFromRight (30).reduced (0, 3));
            {
                auto block = tools;
                splitButton.setBounds (block.removeFromLeft (tools.getWidth() / 2).reduced (2, 3));
                deleteClipButton.setBounds (block.removeFromLeft (tools.getWidth() / 3).reduced (2, 3));
            }
            const int unit = tools.getWidth() / 10;
            cutButton.setBounds (tools.removeFromLeft (unit * 3).reduced (2, 3));
            repeatButton.setBounds (tools.removeFromLeft (unit * 2).reduced (2, 3));
            silenceButton.setBounds (tools.removeFromLeft (unit * 3).reduced (2, 3));
            restoreButton.setBounds (tools.reduced (2, 3));
        }
        area.removeFromTop (4);
        auto marks = area.removeFromTop (24);
        area.removeFromTop (2);
        auto top = area.removeFromTop (24);
        area.removeFromBottom (10);
        view.setBounds (area);
        ruler.setBounds (top.withTrimmedLeft (Lane::meterWidth).withTrimmedRight (Lane::panelWidth + view.getScrollBarThickness()));
        sections.setBounds (marks.withTrimmedLeft (Lane::meterWidth).withTrimmedRight (Lane::panelWidth + view.getScrollBarThickness()));
        layoutLanes();
    }

private:
    enum class Tool { move, scissor, range };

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

    // ---- marcações ----
    void sectionsChanged()
    {
        sections.repaint();
        repaintLanes();
        repaint();
    }

    void addMarker (double time, const juce::String& name)
    {
        auto* song = engine.multitrack.song();
        if (song == nullptr || name.trim().isEmpty()) return;
        for (auto& m : song->markers)
            if (std::abs (m.time - time) < 0.25) { m.name = name.trim(); sectionsChanged(); return; }
        song->markers.push_back ({ time, name.trim() });
        song->sortMarkers();
        sectionsChanged();
    }

    void askName (const juce::String& title, const juce::String& current, std::function<void (juce::String)> done)
    {
        auto* box = new juce::AlertWindow (title, {}, juce::MessageBoxIconType::NoIcon, this);
        box->addTextEditor ("name", current);
        box->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        box->addButton ("Cancelar", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        box->enterModalState (true, juce::ModalCallbackFunction::create ([box, done] (int result)
        {
            if (result == 1) done (box->getTextEditorContents ("name"));
        }), true);
    }

    static juce::StringArray sectionNames()
    {
        return { "Intro", "Verso 1", "Verso 2", U ("Pré-refrão"), U ("Refrão"), "Ponte", "Solo", "Instrumental", "Tag", "Final" };
    }

    void addMarkerMenu()
    {
        auto* song = engine.multitrack.song();
        if (song == nullptr) return;
        // o instante é o do clique no botão, não o da escolha no menu
        const double time = song->nearestBar (engine.multitrack.getPosition(), engine.beatsPerBar.load());
        juce::Component::SafePointer<VSView> safe (this);
        const auto* asked = song;
        auto add = [safe, asked, time] (const juce::String& name)
        {
            if (safe != nullptr && safe->engine.multitrack.song() == asked) safe->addMarker (time, name);
        };
        juce::PopupMenu menu;
        menu.addSectionHeader (U ("Marcar em ") + clockText (time));
        for (const auto& name : sectionNames())
            menu.addItem (name, [add, name] { add (name); });
        menu.addSeparator();
        menu.addItem (U ("Outro nome…"), [safe, add] { if (safe != nullptr) safe->askName (U ("Nome da marcação"), {}, add); });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (addMarkButton));
    }

    void markerMenu (int index)
    {
        auto* song = engine.multitrack.song();
        if (song == nullptr || ! juce::isPositiveAndBelow (index, (int) song->markers.size())) return;
        juce::Component::SafePointer<VSView> safe (this);
        const auto* asked = song;
        // a música pode ter mudado enquanto o menu estava aberto
        auto change = [safe, asked, index] (std::function<void (Song&)> edit)
        {
            if (safe == nullptr) return;
            auto* current = safe->engine.multitrack.song();
            if (current != asked || ! juce::isPositiveAndBelow (index, (int) current->markers.size())) return;
            edit (*current);
            current->sortMarkers();
            safe->sectionsChanged();
        };
        auto rename = [change, index] (const juce::String& name)
        {
            if (name.trim().isNotEmpty()) change ([index, name] (Song& s) { s.markers[(size_t) index].name = name.trim(); });
        };
        juce::PopupMenu names;
        for (const auto& name : sectionNames())
            names.addItem (name, [rename, name] { rename (name); });
        const auto current = song->markers[(size_t) index].name;
        const double here = song->nearestBar (engine.multitrack.getPosition(), engine.beatsPerBar.load());
        juce::PopupMenu menu;
        menu.addSubMenu ("Trocar por", names);
        menu.addItem (U ("Renomear…"), [safe, rename, current] { if (safe != nullptr) safe->askName (U ("Nome da marcação"), current, rename); });
        menu.addItem (U ("Mover para o cursor (") + clockText (here) + ")",
                      [change, index, here] { change ([index, here] (Song& s) { s.markers[(size_t) index].time = here; }); });
        menu.addSeparator();
        const double start = song->markers[(size_t) index].time;
        const double end = index + 1 < (int) song->markers.size() ? song->markers[(size_t) index + 1].time : engine.multitrack.getLength();
        menu.addItem (U ("Cortar esta parte da música"), [safe, start, end] { if (safe != nullptr) safe->cutRange (start, end); });
        menu.addItem (U ("Repetir esta parte"), [safe, start, end] { if (safe != nullptr) safe->repeatRange (start, end); });
        menu.addSeparator();
        menu.addItem (U ("Voltar a música ao original"), [safe] { if (safe != nullptr) safe->restoreOriginal(); });
        menu.addItem (U ("Excluir marcação"), [change, index] { change ([index] (Song& s) { s.markers.erase (s.markers.begin() + index); }); });
        menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition());
    }

    // Faixa com os blocos das partes: clicar pula para a parte, arrastar a divisa a move,
    // clique direito edita.
    struct Sections : juce::Component
    {
        explicit Sections (VSView& v) : owner (v) {}

        int xOf (double time) const
        {
            const double length = owner.engine.multitrack.getLength();
            return length > 0 ? juce::roundToInt (time / length * getWidth()) : 0;
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (colours::display);
            auto* song = owner.engine.multitrack.song();
            const double length = owner.engine.multitrack.getLength();
            if (song == nullptr || length <= 0) return;
            g.setFont (font (12.0f, true));
            if (song->markers.empty())
            {
                g.setColour (colours::dim);
                g.drawText (U ("Sem marcações: toque a música e use “+ Marcação” no começo de cada parte"),
                            getLocalBounds().reduced (8, 0), juce::Justification::centredLeft);
                return;
            }
            const int now = song->sectionAt (owner.engine.multitrack.getPosition());
            for (int i = 0; i < (int) song->markers.size(); ++i)
            {
                const auto& m = song->markers[(size_t) i];
                const int left = xOf (m.time);
                const int right = i + 1 < (int) song->markers.size() ? xOf (song->markers[(size_t) i + 1].time) : getWidth();
                const juce::Rectangle<int> block (left, 0, juce::jmax (3, right - left - 1), getHeight());
                g.setColour (sectionColour (m.name).withMultipliedBrightness (i == now ? 1.15f : 0.6f));
                g.fillRect (block);
                if (i == now)
                {
                    g.setColour (juce::Colours::white);
                    g.drawRect (block, 2);
                }
                g.setColour (juce::Colours::white);
                g.drawText (m.name, block.reduced (5, 0), juce::Justification::centredLeft);
            }
        }

        int edgeAt (int x) const
        {
            if (auto* song = owner.engine.multitrack.song())
                for (int i = 0; i < (int) song->markers.size(); ++i)
                    if (std::abs (x - xOf (song->markers[(size_t) i].time)) <= 4) return i;
            return -1;
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            setMouseCursor (edgeAt (e.x) >= 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            dragging = -1;
            auto* song = owner.engine.multitrack.song();
            const double length = owner.engine.multitrack.getLength();
            if (song == nullptr || length <= 0) return;
            const int edge = edgeAt (e.x);
            const int block = edge >= 0 ? edge : song->sectionAt (e.x / (double) getWidth() * length);
            if (e.mods.isPopupMenu()) { owner.markerMenu (block); return; }
            if (edge >= 0) { dragging = edge; return; }
            owner.engine.multitrack.seek (block >= 0 ? song->markers[(size_t) block].time : 0.0);
            owner.sectionsChanged();
            owner.moveCursor();
        }

        // a divisa anda de compasso em compasso, sem passar das vizinhas
        void mouseDrag (const juce::MouseEvent& e) override
        {
            auto* song = owner.engine.multitrack.song();
            const double length = owner.engine.multitrack.getLength();
            if (dragging < 0 || song == nullptr || dragging >= (int) song->markers.size() || length <= 0) return;
            const double time = song->nearestBar (juce::jlimit (0.0, length, e.x / (double) getWidth() * length),
                                                  owner.engine.beatsPerBar.load());
            const bool afterPrevious = dragging == 0 || time > song->markers[(size_t) dragging - 1].time + 0.1;
            const bool beforeNext = dragging + 1 >= (int) song->markers.size() || time < song->markers[(size_t) dragging + 1].time - 0.1;
            if (! afterPrevious || ! beforeNext) return;
            song->markers[(size_t) dragging].time = time;
            owner.sectionsChanged();
        }

        VSView& owner;
        int dragging = -1;
    };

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
                if (const auto beats = song->timelineBeats(); ! beats.empty() && getWidth() / (double) beats.size() >= 3.0)
                {
                    g.setColour (colours::accent.withAlpha (0.8f));
                    for (double beat : beats)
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

        // divisas das partes por cima das ondas
        void paintOverChildren (juce::Graphics& g) override
        {
            auto* song = owner.engine.multitrack.song();
            const double length = owner.engine.multitrack.getLength();
            if (song == nullptr || length <= 0) return;
            const auto area = wave();
            if (cutX >= 0)
            {
                g.setColour (juce::Colours::white);
                g.fillRect (cutX - 1, area.getY(), 2, area.getHeight());
            }
            g.setColour (juce::Colours::white.withAlpha (0.45f));
            for (auto& m : song->markers)
                g.fillRect (area.getX() + juce::roundToInt (m.time / length * area.getWidth()), area.getY(), 1, area.getHeight());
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
            auto* song = owner.engine.multitrack.song();
            auto xOf = [&area, length] (double t) { return area.getX() + juce::roundToInt (t / length * area.getWidth()); };
            if (length > 0 && song != nullptr)
            {
                g.setColour (colours::background.withAlpha (0.85f));
                g.fillRect (area);   // onde não há bloco, fica vazio
                const auto list = song->clipsOf (info);
                for (int i = 0; i < (int) list.size(); ++i)
                    drawClip (g, area, list[(size_t) i], list[(size_t) i].at, length, on,
                              owner.selTrack == &info && owner.selClip == i);
                if (dragging >= 0 && dragging < (int) list.size())   // para onde o bloco vai
                    drawClip (g, area, list[(size_t) dragging], dragAt, length, on, true, 0.7f);
            }
            if (length > 0)
            {
                for (auto& r : info.silences)
                {
                    const auto block = area.withX (xOf (r.start)).withWidth (juce::jmax (1, xOf (r.end) - xOf (r.start)));
                    g.setColour (colours::background.withAlpha (0.82f));
                    g.fillRect (block);
                    g.setColour (colours::dim);
                    g.setFont (font (12.0f));
                    g.drawText (U ("silêncio"), block, juce::Justification::centred);
                }
                if (owner.selectionActive())
                {
                    const auto block = area.withX (xOf (owner.selFrom)).withWidth (juce::jmax (1, xOf (owner.selTo) - xOf (owner.selFrom)));
                    g.setColour (juce::Colours::white.withAlpha (owner.selTrack == &info ? 0.35f : 0.14f));
                    g.fillRect (block);
                    g.setColour (juce::Colours::white);
                    if (owner.selTrack == &info) g.drawRect (block, 2);
                }
            }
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

        void drawClip (juce::Graphics& g, juce::Rectangle<int> area, const Clip& clip, double at, double length,
                       bool on, bool selected, float opacity = 1.0f)
        {
            const int left = area.getX() + juce::roundToInt (at / length * area.getWidth());
            const int right = area.getX() + juce::roundToInt ((at + clip.length()) / length * area.getWidth());
            const juce::Rectangle<int> block (left, area.getY(), juce::jmax (2, right - left - 1), area.getHeight());
            g.setColour ((on ? colour : colour.withSaturation (0.12f).darker (0.5f)).withMultipliedAlpha (opacity));
            g.fillRect (block);
            g.setColour (juce::Colours::black.withAlpha (0.72f * opacity));
            if (thumbnail.getTotalLength() > 0)
                thumbnail.drawChannel (g, block.reduced (0, 6), clip.start, clip.end, 0, 1.0f);
            g.setColour (juce::Colours::white.withAlpha (selected ? 1.0f : 0.35f));
            g.drawRect (block, selected ? 2 : 1);
        }

        double timeAt (int x) const
        {
            const auto area = wave();
            return owner.engine.multitrack.getLength() * juce::jlimit (0.0, 1.0, (x - area.getX()) / (double) juce::jmax (1, area.getWidth()));
        }

        // a tesoura vale com a ferramenta escolhida ou segurando Option (Alt) + Shift
        bool cutting (const juce::ModifierKeys& mods) const
        {
            return owner.tool == Tool::scissor || (mods.isAltDown() && mods.isShiftDown());
        }
        // corte sem encaixar no compasso: Cmd no atalho; Option com a ferramenta
        static bool freeCut (const juce::ModifierKeys& mods)
        {
            return mods.isAltDown() && mods.isShiftDown() ? mods.isCommandDown() : mods.isAltDown();
        }

        // cursor e linha mostrando onde o corte vai cair
        void showPointer (juce::Point<int> at, const juce::ModifierKeys& mods)
        {
            const bool inside = wave().contains (at), scissor = inside && cutting (mods);
            setMouseCursor (! inside ? juce::MouseCursor (juce::MouseCursor::NormalCursor)
                            : scissor ? scissorCursor()
                            : juce::MouseCursor (owner.tool == Tool::range ? juce::MouseCursor::IBeamCursor
                                                                           : juce::MouseCursor::DraggingHandCursor));
            int next = -1;
            const double length = owner.engine.multitrack.getLength();
            if (scissor && length > 0)
                next = wave().getX() + juce::roundToInt (owner.snapped (timeAt (at.x), freeCut (mods)) / length * wave().getWidth());
            if (next != cutX) { cutX = next; repaint(); }
        }
        void mouseMove (const juce::MouseEvent& e) override  { showPointer (e.getPosition(), e.mods); }
        void mouseEnter (const juce::MouseEvent& e) override { showPointer (e.getPosition(), e.mods); }
        void mouseExit (const juce::MouseEvent&) override    { if (cutX >= 0) { cutX = -1; repaint(); } }
        void modifierKeysChanged (const juce::ModifierKeys& mods) override { showPointer (getMouseXYRelative(), mods); }

        // Mover: escolhe e arrasta blocos. Tesoura: corta. Selecionar: marca um trecho.
        void mouseDown (const juce::MouseEvent& e) override
        {
            dragging = -1;
            pressed = wave().contains (e.getMouseDownPosition());
            auto* song = owner.engine.multitrack.song();
            if (! pressed || song == nullptr) return;
            const int clip = song->clipAt (info, timeAt (e.x));
            if (e.mods.isPopupMenu())
            {
                pressed = false;
                if (clip >= 0 && ! owner.selectionActive()) owner.selectClip (info, clip);
                owner.editMenu (&info);
                return;
            }
            if (cutting (e.mods)) { pressed = false; owner.split (info, timeAt (e.x), freeCut (e.mods)); return; }
            if (owner.tool == Tool::move)
            {
                if (clip >= 0) owner.selectClip (info, clip);
                else owner.clearSelection();
            }
        }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (! pressed || std::abs (e.getDistanceFromDragStartX()) <= 4) return;
            if (owner.tool == Tool::range)
            {
                owner.select (info, e.getMouseDownX() - meterWidth, e.x - meterWidth, wave().getWidth(), e.mods.isAltDown());
                return;
            }
            auto* song = owner.engine.multitrack.song();
            if (song == nullptr || owner.selTrack != &info || owner.selClip < 0) return;
            const auto list = song->clipsOf (info);
            if (owner.selClip >= (int) list.size()) return;
            dragging = owner.selClip;
            const double delta = e.getDistanceFromDragStartX() / (double) juce::jmax (1, wave().getWidth())
                                     * owner.engine.multitrack.getLength();
            dragAt = owner.movedTo (list[(size_t) dragging], delta, e.mods.isAltDown());
            repaint();
        }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (! pressed) return;
            if (dragging >= 0)
            {
                const int index = dragging;
                dragging = -1;
                owner.moveClip (info, index, dragAt);
                repaint();
                return;
            }
            if (e.mouseWasDraggedSinceMouseDown()) return;
            if (owner.tool == Tool::range) owner.clearSelection();
            owner.seekTo (e.x - meterWidth, wave().getWidth());
            owner.moveCursor();
        }
        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (owner.tool == Tool::move && ! cutting (e.mods) && wave().contains (e.getPosition())) owner.split (info, timeAt (e.x), e.mods.isAltDown());
        }
        bool pressed = false;
        int dragging = -1, cutX = -1;
        double dragAt = 0.0;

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

    // ---- edição ----
    bool selectionActive() const { return selTo - selFrom > 0.05; }

    void select (TrackInfo& track, int x1, int x2, int width, bool free)
    {
        auto* song = engine.multitrack.song();
        const double length = engine.multitrack.getLength();
        if (song == nullptr || length <= 0 || width <= 0) return;
        auto at = [&] (int x)
        {
            const double t = length * juce::jlimit (0.0, 1.0, x / (double) width);
            if (free || x <= 3) return x <= 3 ? 0.0 : t;
            if (x >= width - 3) return length;
            return juce::jlimit (0.0, length, song->nearestBar (t, engine.beatsPerBar.load()));
        };
        const double a = at (juce::jmin (x1, x2)), b = at (juce::jmax (x1, x2));
        selFrom = a;
        selTo = b;
        selTrack = &track;
        selectionChanged();
    }

    void setTool (Tool next)
    {
        tool = next;
        moveTool.setToggleState (tool == Tool::move, juce::dontSendNotification);
        scissorTool.setToggleState (tool == Tool::scissor, juce::dontSendNotification);
        rangeTool.setToggleState (tool == Tool::range, juce::dontSendNotification);
        message = tool == Tool::scissor ? U ("Tesoura: clique na faixa onde quer cortar.")
                : tool == Tool::range ? U ("Selecionar: arraste sobre um trecho.")
                                      : U ("Mover: arraste um bloco para mudar de lugar. Option + Shift + clique corta.");
        clearSelection();
    }

    void selectClip (TrackInfo& track, int index)
    {
        selFrom = selTo = 0.0;
        selTrack = &track;
        selClip = index;
        selectionChanged();
    }

    // encaixa no compasso, a não ser com Alt
    double snapped (double seconds, bool free) const
    {
        auto* song = engine.multitrack.song();
        return song == nullptr || free ? seconds : song->nearestBar (seconds, engine.beatsPerBar.load());
    }

    void split (TrackInfo& track, double seconds, bool free)
    {
        auto* target = &track;
        const double at = snapped (seconds, free);
        applyEdit ([target, at, seconds] (Song& s) { return s.splitClip (*target, at) || s.splitClip (*target, seconds); },
                   U ("Bloco cortado. Use Mover para arrastar ou excluir um dos pedaços."),
                   U ("Não há o que cortar nesse ponto."));
    }

    void splitAtCursor()
    {
        if (selTrack != nullptr) split (*selTrack, engine.multitrack.getPosition(), false);
    }

    void deleteSelectedClip()
    {
        auto* track = selTrack;
        const int index = selClip;
        if (track == nullptr || index < 0) return;
        applyEdit ([track, index] (Song& s) { return s.removeClip (*track, index); }, U ("Bloco excluído."),
                   U ("Não foi possível excluir o bloco."));
    }

    // Desloca o bloco em `delta` segundos, andando de compasso em compasso.
    double movedTo (const Clip& clip, double delta, bool free) const
    {
        if (free) return juce::jmax (0.0, clip.at + delta);
        return juce::jmax (0.0, clip.at + snapped (clip.at + delta, false) - snapped (clip.at, false));
    }

    void moveClip (TrackInfo& track, int index, double newAt)
    {
        auto* target = &track;
        applyEdit ([target, index, newAt] (Song& s) { return s.moveClip (*target, index, newAt); }, U ("Bloco movido."), {});
    }

    void clearSelection()
    {
        selClip = -1;
        selFrom = selTo = 0.0;
        selTrack = nullptr;
        selectionChanged();
    }

    void selectionChanged()
    {
        const bool active = selectionActive();
        for (auto* b : { &cutButton, &repeatButton, &silenceButton, &restoreButton })
            b->setVisible (active);
        closeButton.setVisible (active || selClip >= 0);
        splitButton.setVisible (selClip >= 0);
        deleteClipButton.setVisible (selClip >= 0);
        if (active)
            silenceButton.setButtonText (U ("Silenciar ") + (selTrack != nullptr ? selTrack->name : juce::String()));
        repaintLanes();
        repaint();
    }

    struct Snapshot
    {
        std::vector<Region> arrangement;
        std::vector<Marker> markers;
        std::vector<std::pair<TrackInfo*, std::vector<Region>>> silences;
        std::vector<std::pair<TrackInfo*, std::pair<bool, std::vector<Clip>>>> clips;
    };

    // Toda edição passa por aqui, para poder ser desfeita.
    void applyEdit (const std::function<bool (Song&)>& change, const juce::String& done,
                    const juce::String& failed = juce::String::fromUTF8 ("Não dá para fazer isso: a música ficaria vazia ou longa demais."))
    {
        auto* song = engine.multitrack.song();
        if (song == nullptr) return;
        if (song != historySong) { history.clear(); historySong = song; }
        Snapshot before { song->arrangement, song->markers, {}, {} };
        for (auto& t : song->tracks)
        {
            before.silences.push_back ({ t.get(), t->silences });
            before.clips.push_back ({ t.get(), { t->ownClips, t->clips } });
        }
        bool ok = false;
        engine.multitrack.edit ([&] (Song& s) { ok = change (s); });
        if (ok)
        {
            history.push_back (std::move (before));
            if (history.size() > 50) history.erase (history.begin());
        }
        message = ok ? done : failed;
        clearSelection();
        sections.repaint();
        ruler.repaint();
    }

    void cutRange (double from, double to)
    {
        applyEdit ([from, to] (Song& s) { return s.cut (from, to); }, U ("Trecho cortado. Desfazer traz de volta."));
    }

    void repeatRange (double from, double to)
    {
        applyEdit ([from, to] (Song& s) { return s.repeat (from, to); }, U ("Trecho repetido."));
    }

    void silenceSelection (bool silent)
    {
        auto* track = selTrack;
        const double from = selFrom, to = selTo;
        applyEdit ([track, from, to, silent] (Song&)
        {
            if (track == nullptr) return false;
            if (silent) Song::silence (*track, from, to);
            else Song::unsilence (*track, from, to);
            return true;
        }, silent ? U ("Trecho silenciado nesta faixa.") : U ("Som de volta neste trecho."));
    }

    void restoreOriginal()
    {
        applyEdit ([] (Song& s)
        {
            s.arrangement.clear();
            for (auto& t : s.tracks) { t->silences.clear(); t->clips.clear(); t->ownClips = false; }
            const double total = s.length();
            s.markers.erase (std::remove_if (s.markers.begin(), s.markers.end(),
                                             [total] (const Marker& m) { return m.time >= total; }), s.markers.end());
            return true;
        }, U ("Música de volta ao original (confira as marcações)."));
    }

    void editMenu (TrackInfo* track)
    {
        juce::Component::SafePointer<VSView> safe (this);
        const bool active = selectionActive();
        const double from = selFrom, to = selTo;
        juce::PopupMenu menu;
        if (selClip >= 0 && track == selTrack)
        {
            menu.addItem (U ("Cortar no cursor (tesoura)"), [safe] { if (safe != nullptr) safe->splitAtCursor(); });
            menu.addItem (U ("Excluir este bloco"), [safe] { if (safe != nullptr) safe->deleteSelectedClip(); });
            menu.addSeparator();
        }
        menu.addItem (U ("Cortar o trecho da música (todas as faixas)"), active, false,
                      [safe, from, to] { if (safe != nullptr) safe->cutRange (from, to); });
        menu.addItem (U ("Repetir o trecho"), active, false, [safe, from, to] { if (safe != nullptr) safe->repeatRange (from, to); });
        menu.addItem (U ("Silenciar só esta faixa"), active && track == selTrack, false,
                      [safe] { if (safe != nullptr) safe->silenceSelection (true); });
        menu.addItem (U ("Voltar o som desta faixa"), active && track == selTrack, false,
                      [safe] { if (safe != nullptr) safe->silenceSelection (false); });
        menu.addSeparator();
        menu.addItem (U ("Desfazer"), ! history.empty(), false, [safe] { if (safe != nullptr) safe->undo(); });
        menu.addItem (U ("Voltar a música ao original"), [safe] { if (safe != nullptr) safe->restoreOriginal(); });
        menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition());
    }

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
        sections.repaint();
        repaint (infoRow);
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
        history.clear();
        historySong = nullptr;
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
        const double position = engine.multitrack.getPosition(), length = song->sourceLength;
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
        if (stems::personalEngine (Host::dataFolder()) != juce::File()) { chooseSong(); return; }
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
            juce::Array<juce::File> files;
            for (auto* name : stems::trackOrder)
                if (const auto file = done->folder.getChildFile (juce::String (name) + ".wav"); file.existsAsFile())
                    files.add (file);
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
        const bool any = engine.multitrack.song() != nullptr;
        addMarkButton.setEnabled (any);
        undoButton.setEnabled (any && engine.multitrack.song() == historySong && ! history.empty());
    }

    Engine& engine;
    juce::TextButton importButton, separateButton, removeButton;
    Assignable<juce::TextButton> playButton, stopButton;
    juce::ListBox songList;
    juce::AudioFormatManager formats;
    juce::AudioThumbnailCache cache { 32 };
    Ruler ruler { *this };
    Sections sections { *this };
    Assignable<juce::TextButton> prevMarkButton, nextMarkButton;
    juce::TextButton addMarkButton;
    juce::TextButton moveTool, scissorTool, rangeTool, splitButton, deleteClipButton;
    Tool tool = Tool::move;
    int selClip = -1;
    juce::TextButton undoButton, cutButton, repeatButton, silenceButton, restoreButton, closeButton;
    double selFrom = 0.0, selTo = 0.0;
    TrackInfo* selTrack = nullptr;
    int selectionLabelWidth = 170;
    std::vector<Snapshot> history;
    const Song* historySong = nullptr;
    juce::Rectangle<int> infoRow;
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
