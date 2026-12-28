#pragma once
// Arpejador (painel) e piano roll de bateria.
#include "Panels.h"

namespace cl
{
//==============================================================================
class ArpPanel : public Form
{
public:
    explicit ArpPanel (Strip& s)
    {
        auto& a = s.arpSettings;
        toggle (U ("Arpejador ligado"), a.on, [&a] (bool v) { a.on = v; });
        juce::StringArray modes;
        for (auto* const* n = arpModeNames(); *n != nullptr; ++n) modes.add (juce::String::fromUTF8 (*n));
        choice ("Modo", modes, a.mode, [&a] (int i) { a.mode = i; });
        juce::StringArray rates;
        for (auto& r : arpRates()) rates.add (r.name);
        choice ("Velocidade (passo)", rates, a.rate, [&a] (int i) { a.rate = i; });
        slider ("Oitavas", 1, 4, 1, a.octaves, [&a] (double v) { a.octaves = (int) v; });
        slider (U ("Duração da nota (%)"), 5, 100, 1, a.gate, [&a] (double v) { a.gate = (int) v; });
        slider ("Swing (%)", 0, 100, 1, a.swing, [&a] (double v) { a.swing = (int) v; });
        slider ("Intensidade", 0, 127, 1, a.velocity, [&a] (double v) { a.velocity = (int) v; })
            .textFromValueFunction = [] (double v) { return v < 1 ? juce::String (U ("tocada")) : juce::String ((int) v); };
        toggle (U ("Segurar (latch)"), a.latch, [&a] (bool v) { a.latch = v; });
        for (auto* child : getChildren())
            if (auto* sl = dynamic_cast<juce::Slider*> (child))
                sl->updateText();
    }
};

//==============================================================================
// Comandos do sequenciador (botões das telas e controle MIDI).
inline void seqToggle (Strip& strip)
{
    auto& seq = strip.seq;
    if (seq.running.load()) { seq.running = false; seq.recording = false; return; }
    seq.countIn = false;
    seq.restart = true;
    seq.running = true;
}

// Só uma trilha grava de cada vez. Parada, ela começa com um compasso de contagem.
inline void seqRecord (Engine& engine, Strip& strip, bool on)
{
    auto& seq = strip.seq;
    if (! on) { seq.recording = false; return; }
    for (auto* patch : engine.concert->everyPatch())
        for (auto& other : patch->strips)
            other->seq.recording = false;
    if (! seq.running.load())
    {
        seq.countIn = true;
        seq.restart = true;
        seq.running = true;
    }
    seq.recording = true;
}

inline void seqClear (Strip& strip)
{
    strip.seq.edit ([] (std::vector<DrumHit>& h) { h.clear(); });
    ++strip.seq.revision;
}

inline void seqToggleAll (Engine& engine)
{
    std::vector<Strip*> all;
    bool any = false;
    for (auto* patch : { engine.activePatch(), engine.concert->global.get() })
        if (patch != nullptr)
            for (auto& strip : patch->strips)
            {
                all.push_back (strip.get());
                any = any || strip->seq.running.load();
            }
    for (auto* strip : all)
        if (any) { strip->seq.running = false; strip->seq.recording = false; }
        else if (! strip->seq.empty()) seqToggle (*strip);
}

// Cenas do patch ativo: cada uma é um trecho da música, com o que cada canal toca nela.
inline void sceneLaunch (Engine& engine, int scene)
{
    auto* patch = engine.activePatch();
    if (patch == nullptr || ! juce::isPositiveAndBelow (scene, (int) patch->scenes.size())) return;
    patch->scene = scene;
    for (auto* p : { patch, engine.concert->global.get() })
        for (auto& strip : p->strips)
            strip->seq.launch (scene);
}

inline void sceneStopAll (Engine& engine)
{
    for (auto* patch : { engine.activePatch(), engine.concert->global.get() })
        if (patch != nullptr)
            for (auto& strip : patch->strips)
                strip->seq.running = false, strip->seq.recording = false, strip->seq.queued = -1;
}

// A cena nova nasce como cópia da que está valendo, pronta para ser alterada.
inline void sceneAdd (Engine& engine)
{
    auto* patch = engine.activePatch();
    if (patch == nullptr || (int) patch->scenes.size() >= maxScenes) return;
    const int from = patch->scene, to = (int) patch->scenes.size();
    patch->scenes.push_back ("Cena " + juce::String (to + 1));
    for (auto* p : { patch, engine.concert->global.get() })
        for (auto& strip : p->strips)
            strip->seq.copyScene (from, to);
    sceneLaunch (engine, to);
}

// Os canais do concerto são de todos os patches: o que eles têm na cena não é apagado.
inline void sceneRemove (Engine& engine, int scene)
{
    auto* patch = engine.activePatch();
    if (patch == nullptr || patch->scenes.size() < 2 || ! juce::isPositiveAndBelow (scene, (int) patch->scenes.size())) return;
    patch->scenes.erase (patch->scenes.begin() + scene);
    for (auto& strip : patch->strips)
        strip->seq.removeScene (scene);
    if (patch->scene > scene || patch->scene >= (int) patch->scenes.size()) --patch->scene;
}

//==============================================================================
// Editor do trecho de um canal: peças de bateria ou notas, com desenho, seleção, escala e chance.
class DrumRollPanel : public juce::Component, private juce::Timer
{
public:
    DrumRollPanel (Engine& e, Strip& s) : engine (e), strip (s)
    {
        strip.seq.drain();
        shownRevision = strip.seq.revision.load();
        sceneShown = playing = strip.seq.scene.load();
        hits = strip.seq.copy (sceneShown);
        if (strip.seq.noteMode.load()) selectedNote = hits.empty() ? 60 : hits.front().note;
        setWantsKeyboardFocus (true);

        auto button = [this] (juce::TextButton& b, const juce::String& text, const juce::String& tip, std::function<void()> action)
        {
            b.setButtonText (text);
            b.setTooltip (tip);
            b.setWantsKeyboardFocus (false);
            b.onClick = std::move (action);
            addAndMakeVisible (b);
        };
        button (play, "", {}, [this] { seqToggle (strip); refreshButtons(); });
        button (record, U ("● Gravar"), U ("Grava o que você tocar, por cima do que já está escrito"), [this] { toggleRecord(); });
        button (rescueButton, U ("Resgatar"), U ("Traz para o trecho a última frase que você tocou, mesmo sem ter apertado Gravar"), [this] { rescue(); });
        button (drawTool, U ("Desenhar"), U ("Clique escreve e apaga"), [this] { setTool (false); });
        button (selectTool, "Selecionar", U ("Arraste para selecionar; arraste as notas para mover (com Alt, copiar)"), [this] { setTool (true); });
        button (duplicateButton, "Duplicar", U ("Repete a seleção logo depois (Cmd/Ctrl+D)"), [this] { duplicateSelection(); });
        button (deleteButton, "Apagar", U ("Apaga a seleção (Delete)"), [this] { deleteSelection(); });
        button (quantizeButton, "Quantizar", U ("Encaixa na grade a seleção, ou tudo se nada estiver selecionado"), [this] { quantizeSelection(); });
        button (undo, "Desfazer", {}, [this] { undoLast(); });
        button (clear, "Limpar", {}, [this] { remember(); hits.clear(); selection.clear(); commit(); });
        button (templates, U ("Modelos ▾"), {}, [this] { templateMenu(); });
        button (doubleIt, U ("Dobrar ×2"), U ("Dobra o número de compassos repetindo o que já está escrito"), [this] { doubleLength(); });
        button (importMidi, U ("Importar MIDI…"), {}, [this] { chooseImport(); });
        button (exportMidi, U ("Exportar MIDI…"), {}, [this] { chooseExport(); });
        button (laneButton, "", U ("O que o gráfico de baixo mostra e altera"), [this] { showChance = ! showChance; refreshButtons(); velocity.repaint(); });

        snapRecord.setButtonText (U ("Gravar encaixado na grade"));
        snapRecord.setToggleState (strip.seq.quantize.load() > 0, juce::dontSendNotification);
        snapRecord.onClick = [this] { strip.seq.quantize = snapRecord.getToggleState() ? snapTicks() : 0; };
        usedOnly.setButtonText (U ("Só linhas usadas"));
        usedOnly.onClick = [this] { buildLanes(); layoutRoll(); };
        for (juce::Component* c : { (juce::Component*) &snapRecord, (juce::Component*) &usedOnly })
        {
            c->setWantsKeyboardFocus (false);
            addAndMakeVisible (c);
        }

        fillScenes();
        sceneBox.onChange = [this] { showScene (sceneBox.getSelectedItemIndex()); };
        modeBox.addItemList ({ "Bateria", "Notas" }, 1);
        modeBox.setSelectedItemIndex (strip.seq.noteMode.load() ? 1 : 0, juce::dontSendNotification);
        modeBox.setTooltip (U ("Bateria: uma linha por peça. Notas: teclado completo, com duração da nota, para qualquer instrumento."));
        modeBox.onChange = [this]
        {
            strip.seq.noteMode = modeBox.getSelectedItemIndex() == 1;
            selectedNote = strip.seq.noteMode.load() ? (hits.empty() ? 60 : hits.front().note) : 38;
            selection.clear();
            buildLanes();
            layoutRoll();
            scrollToNotes();
        };
        bars.addItemList ({ "1 compasso", "2 compassos", "4 compassos", "8 compassos", "16 compassos" }, 1);
        bars.onChange = [this]
        {
            strip.seq.setBars (sceneShown, 1 << juce::jlimit (0, 4, bars.getSelectedItemIndex()));
            layoutRoll();
        };
        for (int b = 2; b <= 7; ++b) beats.addItem (juce::String (b) + " tempos", b);
        beats.onChange = [this] { strip.seq.beatsPerBar = beats.getSelectedId(); layoutRoll(); };
        grid.addItemList ({ "Grade 1/4", "Grade 1/8", "Grade 1/16", "Grade 1/32", "Grade 1/8 tercina", "Grade 1/16 tercina" }, 1);
        grid.setSelectedItemIndex (2, juce::dontSendNotification);
        grid.onChange = [this]
        {
            if (snapRecord.getToggleState()) strip.seq.quantize = snapTicks();
            roll.repaint();
            velocity.repaint();
        };
        for (int i = 0; i < 12; ++i) key.addItem (keyName (i), i + 1);
        key.setSelectedItemIndex (lastKey(), juce::dontSendNotification);
        scale.addItemList ({ "Sem escala", "Maior", "Menor", U ("Pentatônica maior"), U ("Pentatônica menor"), "Blues" }, 1);
        scale.setSelectedItemIndex (lastScale(), juce::dontSendNotification);
        key.onChange = scale.onChange = [this]
        {
            lastKey() = key.getSelectedItemIndex();
            lastScale() = scale.getSelectedItemIndex();
            buildLanes();
            layoutRoll();
        };
        for (auto* box : { &sceneBox, &modeBox, &bars, &beats, &grid, &key, &scale })
        {
            box->setWantsKeyboardFocus (false);
            addAndMakeVisible (*box);
        }

        const std::pair<juce::Label*, const char*> captions[] { { &sceneLabel, "Cena" }, { &modeLabel, "Tipo" }, { &barsLabel, "Tamanho" },
                                                                 { &beatsLabel, "Compasso" }, { &gridLabel, "Grade" }, { &scaleLabel, "Escala" } };
        for (auto& [label, text] : captions)
        {
            label->setText (U (text), juce::dontSendNotification);
            label->setFont (font (12.0f, true));
            label->setColour (juce::Label::textColourId, colours::dim);
            addAndMakeVisible (*label);
        }
        hint.setText (U ("Desenhar: clique escreve, arraste para a direita dá duração. Selecionar: arraste; Cmd/Ctrl+C, V, D, A e setas. Botão direito apaga."),
                      juce::dontSendNotification);
        hint.setFont (font (12.0f));
        hint.setColour (juce::Label::textColourId, colours::dim);
        addAndMakeVisible (hint);

        roll.owner = this;
        velocity.owner = this;
        viewport.setViewedComponent (&roll, false);
        viewport.setScrollBarsShown (true, false);
        addAndMakeVisible (viewport);
        addAndMakeVisible (velocity);

        buildLanes();
        setSize (1040, 660);
        refreshButtons();
        layoutRoll();
        scrollToNotes();
        startTimerHz (30);
    }

    ~DrumRollPanel() override { stopTimer(); }

    void paint (juce::Graphics& g) override { g.fillAll (colours::background); }

    void resized() override
    {
        auto area = getLocalBounds().reduced (10);
        auto row = area.removeFromTop (34);
        auto place = [&row] (juce::Component& c, int width, int gap = 6) { c.setBounds (row.removeFromLeft (width)); row.removeFromLeft (gap); };
        place (play, 90);
        place (record, 90);
        place (rescueButton, 96, 20);
        place (drawTool, 92, 2);
        place (selectTool, 92, 20);
        place (duplicateButton, 84);
        place (deleteButton, 70);
        place (quantizeButton, 90);
        clear.setBounds (row.removeFromRight (70));
        row.removeFromRight (6);
        undo.setBounds (row.removeFromRight (84));

        area.removeFromTop (8);
        row = area.removeFromTop (28);
        place (sceneLabel, 40, 0);
        place (sceneBox, 130, 14);
        place (modeLabel, 34, 0);
        place (modeBox, 96, 14);
        place (barsLabel, 62, 0);
        place (bars, 130, 14);
        place (beatsLabel, 68, 0);
        place (beats, 96, 14);
        place (gridLabel, 42, 0);
        place (grid, 150);

        area.removeFromTop (6);
        row = area.removeFromTop (28);
        place (scaleLabel, 48, 0);
        place (key, 76, 4);
        place (scale, 160, 10);
        place (usedOnly, 140, 14);
        place (snapRecord, 200, 14);
        place (templates, 110);
        place (doubleIt, 90);

        area.removeFromTop (8);
        auto bottom = area.removeFromBottom (28);
        importMidi.setBounds (bottom.removeFromLeft (120));
        bottom.removeFromLeft (6);
        exportMidi.setBounds (bottom.removeFromLeft (120));
        bottom.removeFromLeft (6);
        laneButton.setBounds (bottom.removeFromLeft (150));
        bottom.removeFromLeft (10);
        hint.setBounds (bottom);
        area.removeFromBottom (6);
        velocity.setBounds (area.removeFromBottom (86));
        area.removeFromBottom (6);
        viewport.setBounds (area);
        layoutRoll();
    }

    bool keyPressed (const juce::KeyPress& press) override
    {
        const bool command = press.getModifiers().isCommandDown();
        const int code = press.getKeyCode();
        if (command && code == 'A') { setTool (true); selection.clear(); for (auto& h : hits) selection.push_back ({ h.tick, h.note }); roll.repaint(); return true; }
        if (command && code == 'C') { copySelection(); return true; }
        if (command && code == 'V') { paste (lastCell); return true; }
        if (command && code == 'D') { duplicateSelection(); return true; }
        if (command && code == 'Z') { undoLast(); return true; }
        if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) { deleteSelection(); return true; }
        if (code == juce::KeyPress::leftKey)  { nudge (-snapTicks(), 0); return true; }
        if (code == juce::KeyPress::rightKey) { nudge (snapTicks(), 0); return true; }
        if (code == juce::KeyPress::upKey)    { nudge (0, -1); return true; }
        if (code == juce::KeyPress::downKey)  { nudge (0, 1); return true; }
        return false;
    }

private:
    static constexpr int labelWidth = 130;
    int rowH() const { return strip.seq.noteMode.load() ? 16 : 22; }

    struct Lane { juce::String name; int note; };
    using Key = std::pair<int, int>;     // tick, nota
    static int& lastKey()   { static int v = 0; return v; }
    static int& lastScale() { static int v = 0; return v; }
    static std::vector<DrumHit>& clipboard() { static std::vector<DrumHit> v; return v; }

    double pixelsPerTick (int width) const { return juce::jmax (1, width - labelWidth - 12) / (double) juce::jmax (1, totalTicks()); }
    int snapTicks() const
    {
        static const int v[] { 480, 240, 120, 60, 160, 80 };
        return v[juce::jlimit (0, 5, grid.getSelectedItemIndex())];
    }
    int totalTicks() const { return strip.seq.barsOf (sceneShown) * strip.seq.beatsPerBar.load() * seqPpq; }

    bool inScale (int note) const
    {
        static const int masks[][7] { { 0, 2, 4, 5, 7, 9, 11 }, { 0, 2, 3, 5, 7, 8, 10 }, { 0, 2, 4, 7, 9, -1, -1 },
                                      { 0, 3, 5, 7, 10, -1, -1 }, { 0, 3, 5, 6, 7, 10, -1 } };
        const int which = scale.getSelectedItemIndex() - 1;
        if (which < 0 || which > 4) return true;
        const int degree = ((note - key.getSelectedItemIndex()) % 12 + 12) % 12;
        for (int v : masks[which])
            if (v == degree) return true;
        return false;
    }

    struct Roll : public juce::Component
    {
        DrumRollPanel* owner = nullptr;
        void paint (juce::Graphics& g) override { owner->paintRoll (g, *this); }
        void mouseDown (const juce::MouseEvent& e) override { owner->rollDown (e); }
        void mouseDrag (const juce::MouseEvent& e) override { owner->rollDrag (e); }
        void mouseUp (const juce::MouseEvent&) override { owner->rollUp(); }
    };

    struct VelocityLane : public juce::Component
    {
        DrumRollPanel* owner = nullptr;
        void paint (juce::Graphics& g) override { owner->paintVelocity (g, *this); }
        void mouseDown (const juce::MouseEvent& e) override { owner->remember(); owner->velocityMouse (e); }
        void mouseDrag (const juce::MouseEvent& e) override { owner->velocityMouse (e); }
    };

    enum class Drag { none, paint, erase, size, move, band };

    Engine& engine;
    Strip& strip;
    std::vector<DrumHit> hits, beforeMove;
    std::vector<std::vector<DrumHit>> undoStack;
    std::vector<Lane> lanes;
    std::vector<Key> selection, selectionBeforeMove;
    int selectedNote = 38, shownRevision = 0, sceneShown = 0, playing = 0, sizing = -1, sizingStart = 0;
    int newVelocity = 100, lastCell = 0, grabTick = 0, grabLane = 0, moveTicks = 0, moveLanes = 0;
    bool selecting = false, showChance = false, shownRecording = false, copying = false;
    Drag drag = Drag::none;
    juce::Point<int> bandStart;
    juce::Rectangle<int> band;
    float lastPlay = -2.0f;

    juce::TextButton record, play, rescueButton, drawTool, selectTool, duplicateButton, deleteButton, quantizeButton,
                     templates, undo, clear, doubleIt, importMidi, exportMidi, laneButton;
    juce::ToggleButton snapRecord, usedOnly;
    juce::ComboBox sceneBox, bars, beats, grid, modeBox, key, scale;
    juce::Label hint, sceneLabel, modeLabel, barsLabel, beatsLabel, gridLabel, scaleLabel;
    juce::Viewport viewport;
    Roll roll;
    VelocityLane velocity;
    std::unique_ptr<juce::FileChooser> chooser;

    //--------------------------------------------------------------------------
    void fillScenes()
    {
        sceneBox.clear (juce::dontSendNotification);
        auto* patch = engine.activePatch();
        const int count = juce::jmax (1, patch != nullptr ? (int) patch->scenes.size() : 1, sceneShown + 1);
        for (int i = 0; i < count; ++i)
            sceneBox.addItem (patch != nullptr && i < (int) patch->scenes.size() ? patch->scenes[(size_t) i] : "Cena " + juce::String (i + 1), i + 1);
        sceneBox.setSelectedItemIndex (sceneShown, juce::dontSendNotification);
    }

    void showScene (int scene)
    {
        sceneShown = juce::jlimit (0, maxScenes - 1, scene);
        hits = strip.seq.copy (sceneShown);
        selection.clear();
        undoStack.clear();
        fillScenes();
        buildLanes();
        layoutRoll();
        scrollToNotes();
    }

    void buildLanes()
    {
        lanes.clear();
        auto used = [this] (int note) { return std::any_of (hits.begin(), hits.end(), [note] (const DrumHit& h) { return h.note == note; }); };
        const bool fold = usedOnly.getToggleState();
        if (strip.seq.noteMode.load())
        {
            // "Só linhas usadas" com escala escolhida mostra também as notas da escala
            const bool scaled = scale.getSelectedItemIndex() > 0;
            for (int n = 108; n >= 24; --n)
                if (! fold || used (n) || (scaled && inScale (n) && n >= 48 && n <= 84))
                    lanes.push_back ({ noteLabel (n) + " (" + juce::String (n) + ")", n });
        }
        else
        {
            // bateria, do alto para baixo: pratos, chimbais, toms, caixa, bumbo, percussão
            static const int order[] { 49, 57, 52, 55, 53, 51, 59, 46, 42, 44, 50, 48, 47, 45, 43, 41, 40, 38, 37, 39, 36, 35, 54, 56, 58 };
            auto nameOf = [] (int note) -> juce::String
            {
                for (auto& p : DrumMapPanel::pieces())
                    if (p.note == note) return juce::String::fromUTF8 (p.name);
                return noteLabel (note) + " (" + juce::String (note) + ")";
            };
            for (int n : order)
                if (! fold || used (n)) lanes.push_back ({ nameOf (n), n });
            std::vector<int> extra;
            for (auto& h : hits)
                if (std::find (std::begin (order), std::end (order), h.note) == std::end (order)
                    && std::find (extra.begin(), extra.end(), h.note) == extra.end()) extra.push_back (h.note);
            std::sort (extra.rbegin(), extra.rend());
            for (int n : extra) lanes.push_back ({ nameOf (n), n });
        }
        if (lanes.empty()) lanes.push_back ({ noteLabel (60) + " (60)", 60 });
    }

    void scrollToNotes()
    {
        int top = 0;
        if (strip.seq.noteMode.load())
        {
            int highest = 72;
            if (! hits.empty()) { highest = 0; for (auto& h : hits) highest = juce::jmax (highest, h.note); }
            int lane = 0;
            while (lane < (int) lanes.size() - 1 && lanes[(size_t) lane].note > highest + 6) ++lane;
            top = lane * rowH();
        }
        viewport.setViewPosition (0, top);
    }

    void layoutRoll()
    {
        roll.setSize (juce::jmax (200, viewport.getWidth() - viewport.getScrollBarThickness()), (int) lanes.size() * rowH());
        roll.repaint();
        velocity.repaint();
        const int count = strip.seq.barsOf (sceneShown);
        bars.setSelectedItemIndex (count >= 16 ? 4 : count >= 8 ? 3 : count >= 4 ? 2 : count >= 2 ? 1 : 0, juce::dontSendNotification);
        beats.setSelectedId (strip.seq.beatsPerBar.load(), juce::dontSendNotification);
    }

    // notas que a gravação mudou no padrão e cenas trocadas enquanto a janela está aberta
    void syncRecorded()
    {
        strip.seq.drain();
        const int now = strip.seq.scene.load();
        if (now != playing)
        {
            const bool following = sceneShown == playing;
            playing = now;
            if (following) showScene (now);
        }
        if (const int r = strip.seq.revision.load(); r != shownRevision)
        {
            shownRevision = r;
            hits = strip.seq.copy (sceneShown);
            buildLanes();
            layoutRoll();
        }
    }

    void refreshButtons()
    {
        record.setColour (juce::TextButton::buttonColourId, strip.seq.recording.load() ? colours::red.darker (0.2f) : colours::raised);
        const bool on = strip.seq.running.load();
        play.setButtonText (on ? U ("■ Parar") : U ("▶ Tocar"));
        play.setColour (juce::TextButton::buttonColourId, on ? colours::green.darker (0.5f) : colours::raised);
        drawTool.setColour (juce::TextButton::buttonColourId, selecting ? colours::raised : colours::accent);
        selectTool.setColour (juce::TextButton::buttonColourId, selecting ? colours::accent : colours::raised);
        laneButton.setButtonText (showChance ? U ("Gráfico: Chance ▸") : U ("Gráfico: Intensidade ▸"));
    }

    void setTool (bool select)
    {
        selecting = select;
        if (! select) selection.clear();
        refreshButtons();
        roll.repaint();
        grabKeyboardFocus();
    }

    void toggleRecord()
    {
        const bool on = ! strip.seq.recording.load();
        if (on)
        {
            syncRecorded();
            if (sceneShown != strip.seq.scene.load()) { strip.seq.setScene (sceneShown); playing = sceneShown; }
            remember();
            strip.seq.quantize = snapRecord.getToggleState() ? snapTicks() : 0;
        }
        seqRecord (engine, strip, on);
        refreshButtons();
    }

    void rescue()
    {
        syncRecorded();
        if (sceneShown != strip.seq.scene.load()) { strip.seq.setScene (sceneShown); playing = sceneShown; }
        const auto before = hits;
        const int count = strip.seq.rescue();
        if (count == 0)
        {
            hint.setText (U ("Nada para resgatar: toque alguma coisa no teclado primeiro."), juce::dontSendNotification);
            return;
        }
        undoStack.push_back (before);
        syncRecorded();
        hint.setText (juce::String (count) + U (" notas resgatadas. Desfazer volta ao que estava."), juce::dontSendNotification);
        scrollToNotes();
    }

    void remember()
    {
        undoStack.push_back (hits);
        if (undoStack.size() > 50) undoStack.erase (undoStack.begin());
    }

    void undoLast()
    {
        if (undoStack.empty()) return;
        hits = undoStack.back();
        undoStack.pop_back();
        selection.clear();
        commit();
    }

    void store()
    {
        const auto copy = hits;
        strip.seq.editScene (sceneShown, [&copy] (std::vector<DrumHit>& h) { h = copy; });
    }

    void commit()
    {
        store();
        buildLanes();
        layoutRoll();
    }

    int mapped (int note) const
    {
        if (! strip.drumMapOn) return note;
        const int t = strip.drumMap[(size_t) juce::jlimit (0, 127, note)];
        return t < 0 ? note : t;
    }

    int laneOf (int note) const
    {
        for (int i = 0; i < (int) lanes.size(); ++i)
            if (lanes[(size_t) i].note == note) return i;
        return -1;
    }

    bool isSelected (const DrumHit& h) const { return std::find (selection.begin(), selection.end(), Key { h.tick, h.note }) != selection.end(); }

    // ocupação de uma nota na grade: notas gravadas soltas (fora da grade) também são alcançadas
    int findCovering (int tick, int note) const
    {
        const bool pitched = strip.seq.noteMode.load();
        const int snap = snapTicks();
        for (int i = (int) hits.size() - 1; i >= 0; --i)
        {
            const auto& h = hits[(size_t) i];
            const int end = h.tick + (pitched && h.length > 0 ? h.length : snap);
            if (h.note == note && tick + snap > h.tick && tick < end && (tick >= h.tick || h.tick - tick < snap)) return i;
        }
        return -1;
    }

    juce::Rectangle<float> boxOf (const DrumHit& h, double ppt) const
    {
        const int lane = laneOf (h.note), snap = snapTicks();
        const float x = (float) (labelWidth + h.tick * ppt);
        const float w = strip.seq.noteMode.load() ? (float) juce::jmax (5.0, (h.length > 0 ? h.length : snap) * ppt - 1.0)
                                                  : (float) juce::jmax (5.0, juce::jmin (snap * ppt - 1.0, 18.0));
        return { x + 1.0f, (float) (lane * rowH() + 2), w, (float) rowH() - 4.0f };
    }

    //--------------------------------------------------------------------------
    void paintRoll (juce::Graphics& g, Roll& r)
    {
        const int width = r.getWidth();
        const double ppt = pixelsPerTick (width);
        const int perBeat = seqPpq, perBar = strip.seq.beatsPerBar.load() * seqPpq, total = totalTicks();
        const bool pitched = strip.seq.noteMode.load(), scaled = pitched && scale.getSelectedItemIndex() > 0;
        g.fillAll (colours::background);
        for (int i = 0; i < (int) lanes.size(); ++i)
        {
            const int y = i * rowH(), note = lanes[(size_t) i].note;
            const bool sel = note == selectedNote;
            const int semitone = note % 12;
            const bool black = pitched && (semitone == 1 || semitone == 3 || semitone == 6 || semitone == 8 || semitone == 10);
            auto fill = pitched ? (black ? colours::panel.darker (0.35f) : colours::panel)
                                : (i % 2 == 0 ? colours::panel : colours::panel.darker (0.2f));
            if (scaled) fill = inScale (note) ? colours::panel.interpolatedWith (colours::accent, note % 12 == key.getSelectedItemIndex() ? 0.30f : 0.14f)
                                              : colours::panel.darker (0.6f);
            g.setColour (sel ? fill.brighter (0.15f) : fill);
            g.fillRect (0, y, width, rowH());
            g.setColour (sel ? colours::text : colours::dim);
            g.setFont (font (12.5f));
            g.drawText (lanes[(size_t) i].name, 8, y, labelWidth - 12, rowH(), juce::Justification::centredLeft);
        }
        const int snap = snapTicks();
        for (int t = 0; t <= total; t += snap)
        {
            const int x = labelWidth + (int) std::lround (t * ppt);
            g.setColour (t % perBar == 0 ? colours::dim : t % perBeat == 0 ? colours::line.brighter (0.4f) : colours::line.withAlpha (0.5f));
            g.fillRect (x, 0, 1, r.getHeight());
        }
        for (int t = 0; t <= total; t += perBeat)       // tempos que a grade não alcança (tercinas)
        {
            const int x = labelWidth + (int) std::lround (t * ppt);
            g.setColour (t % perBar == 0 ? colours::dim : colours::line.brighter (0.4f));
            g.fillRect (x, 0, 1, r.getHeight());
        }
        const auto colour = channelColour (strip.colour, 0);
        for (auto& h : hits)
        {
            if (h.tick >= total || laneOf (h.note) < 0) continue;
            const auto box = boxOf (h, ppt);
            g.setColour (colour.withBrightness (0.55f + 0.45f * (float) h.velocity / 127.0f).withAlpha (h.chance < 100 ? 0.3f + 0.6f * (float) h.chance / 100.0f : 1.0f));
            g.fillRoundedRectangle (box, 2.5f);
            if (h.chance < 100)
            {
                g.setColour (colour);
                g.drawRoundedRectangle (box, 2.5f, 1.0f);
            }
            if (isSelected (h))
            {
                g.setColour (juce::Colours::white);
                g.drawRoundedRectangle (box.expanded (1.0f), 3.0f, 2.0f);
            }
        }
        if (drag == Drag::band)
        {
            g.setColour (colours::accent.withAlpha (0.2f));
            g.fillRect (band);
            g.setColour (colours::accent);
            g.drawRect (band);
        }
        const float pos = strip.seq.playBeat.load();
        if (strip.seq.running.load() && pos >= 0.0f && sceneShown == strip.seq.scene.load())
        {
            g.setColour (colours::amber);
            g.fillRect (labelWidth + (int) std::lround (pos * seqPpq * ppt), 0, 2, r.getHeight());
        }
    }

    void paintVelocity (juce::Graphics& g, VelocityLane& v)
    {
        const int width = v.getWidth(), height = v.getHeight();
        const double ppt = pixelsPerTick (width);
        g.fillAll (colours::panel.darker (0.3f));
        g.setColour (colours::dim);
        g.setFont (font (12.0f));
        juce::String name = juce::String (selectedNote);
        for (auto& l : lanes) if (l.note == selectedNote) name = l.name;
        g.drawFittedText ((showChance ? juce::String ("Chance: ") : U ("Intensidade: ")) + name, 8, 2, labelWidth - 10, height - 4,
                          juce::Justification::centredLeft, 3);
        const int total = totalTicks();
        for (int t = 0; t <= total; t += strip.seq.beatsPerBar.load() * seqPpq)
            g.fillRect (labelWidth + (int) std::lround (t * ppt), 0, 1, height);
        for (auto& h : hits)
        {
            if (h.note != selectedNote || h.tick >= total) continue;
            const int x = labelWidth + (int) std::lround (h.tick * ppt);
            const float part = showChance ? (float) h.chance / 100.0f : (float) h.velocity / 127.0f;
            const int bar = juce::roundToInt ((float) (height - 8) * part);
            g.setColour (isSelected (h) ? juce::Colours::white : channelColour (strip.colour, 0));
            g.fillRect (x, height - 4 - bar, 5, bar);
        }
    }

    //--------------------------------------------------------------------------
    int tickAt (int x) const { return (int) std::floor ((x - labelWidth) / pixelsPerTick (roll.getWidth())); }
    int laneAt (int y) const { return juce::jlimit (0, (int) lanes.size() - 1, y / rowH()); }

    void rollDown (const juce::MouseEvent& e)
    {
        syncRecorded();
        grabKeyboardFocus();
        drag = Drag::none;
        const int lane = e.y / rowH();
        if (lane < 0 || lane >= (int) lanes.size()) return;
        const int note = lanes[(size_t) lane].note;
        if (e.x < labelWidth)
        {
            selectedNote = note;
            strip.previewNote = mapped (note);
            roll.repaint();
            velocity.repaint();
            return;
        }
        const int snap = snapTicks();
        const int raw = tickAt (e.x), tick = (raw / snap) * snap;
        if (tick < 0 || tick >= totalTicks()) return;
        lastCell = tick;
        selectedNote = note;
        const int covering = findCovering (strip.seq.noteMode.load() ? raw : tick, note);

        if (e.mods.isPopupMenu())
        {
            remember();
            drag = Drag::erase;
            if (covering >= 0) hits.erase (hits.begin() + covering);
        }
        else if (selecting)
        {
            if (covering >= 0)
            {
                const Key key_ { hits[(size_t) covering].tick, note };
                const bool already = isSelected (hits[(size_t) covering]);
                if (e.mods.isShiftDown() && already)
                    selection.erase (std::find (selection.begin(), selection.end(), key_));
                else
                {
                    if (! already && ! e.mods.isShiftDown()) selection.clear();
                    if (! already) selection.push_back (key_);
                    remember();
                    drag = Drag::move;
                    beforeMove = hits;
                    selectionBeforeMove = selection;
                    copying = e.mods.isAltDown();
                    grabTick = raw;
                    grabLane = lane;
                    moveTicks = moveLanes = 0;
                    strip.previewNote = mapped (note);
                }
            }
            else
            {
                if (! e.mods.isShiftDown()) selection.clear();
                drag = Drag::band;
                bandStart = e.getPosition();
                band = {};
            }
        }
        else
        {
            remember();
            if (covering >= 0)
            {
                drag = Drag::erase;
                hits.erase (hits.begin() + covering);
            }
            else
            {
                const bool pitched = strip.seq.noteMode.load();
                hits.push_back ({ tick, note, newVelocity, pitched ? snap : 0 });
                drag = pitched ? Drag::size : Drag::paint;
                sizing = (int) hits.size() - 1;
                sizingStart = tick;
                strip.previewNote = mapped (note);
            }
        }
        store();
        roll.repaint();
        velocity.repaint();
    }

    void rollDrag (const juce::MouseEvent& e)
    {
        if (drag == Drag::none) return;
        const int snap = snapTicks(), raw = tickAt (e.x), tick = juce::jlimit (0, juce::jmax (0, totalTicks() - 1), (raw / snap) * snap);
        const int lane = laneAt (e.y), note = lanes[(size_t) lane].note;
        if (drag == Drag::paint)
        {
            if (findCovering (tick, note) < 0) hits.push_back ({ tick, note, newVelocity });
        }
        else if (drag == Drag::erase)
        {
            if (const int covering = findCovering (tick, note); covering >= 0) hits.erase (hits.begin() + covering);
        }
        else if (drag == Drag::size && sizing >= 0 && sizing < (int) hits.size())
            hits[(size_t) sizing].length = juce::jlimit (snap, juce::jmax (snap, totalTicks() - sizingStart), tick - sizingStart + snap);
        else if (drag == Drag::move)
        {
            const int dt = juce::roundToInt ((raw - grabTick) / (double) snap) * snap, dl = lane - grabLane;
            if (dt == moveTicks && dl == moveLanes) return;
            moveTicks = dt;
            moveLanes = dl;
            moveFrom (beforeMove, selectionBeforeMove, dt, dl, copying);
        }
        else if (drag == Drag::band)
        {
            band = juce::Rectangle<int> (bandStart, e.getPosition());
            const double ppt = pixelsPerTick (roll.getWidth());
            selection.clear();
            for (auto& h : hits)
                if (laneOf (h.note) >= 0 && boxOf (h, ppt).intersects (band.toFloat()))
                    selection.push_back ({ h.tick, h.note });
        }
        store();
        roll.repaint();
        velocity.repaint();
    }

    void rollUp()
    {
        const bool banding = drag == Drag::band;
        drag = Drag::none;
        sizing = -1;
        if (banding) roll.repaint();
    }

    // Reescreve `hits` com as notas de `keys` deslocadas (no tempo e em linhas) a partir de `source`.
    void moveFrom (const std::vector<DrumHit>& source, const std::vector<Key>& keys, int dt, int dl, bool keep)
    {
        std::vector<DrumHit> still, moved;
        for (auto& h : source)
        {
            const bool picked = std::find (keys.begin(), keys.end(), Key { h.tick, h.note }) != keys.end();
            if (! picked || keep) still.push_back (h);
            if (! picked) continue;
            auto m = h;
            m.tick = juce::jlimit (0, juce::jmax (0, totalTicks() - 1), h.tick + dt);
            if (const int from = laneOf (h.note); from >= 0 && dl != 0)
                m.note = lanes[(size_t) juce::jlimit (0, (int) lanes.size() - 1, from + dl)].note;
            moved.push_back (m);
        }
        selection.clear();
        for (auto& m : moved)
        {
            still.erase (std::remove (still.begin(), still.end(), m), still.end());
            still.push_back (m);
            selection.push_back ({ m.tick, m.note });
        }
        hits = std::move (still);
    }

    void nudge (int dt, int dl)
    {
        if (selection.empty()) return;
        remember();
        const auto source = hits;
        const auto keys = selection;
        moveFrom (source, keys, dt, dl, false);
        commit();
    }

    void deleteSelection()
    {
        if (selection.empty()) return;
        remember();
        hits.erase (std::remove_if (hits.begin(), hits.end(), [this] (const DrumHit& h) { return isSelected (h); }), hits.end());
        selection.clear();
        commit();
    }

    void copySelection()
    {
        std::vector<DrumHit> picked;
        for (auto& h : hits)
            if (isSelected (h)) picked.push_back (h);
        if (picked.empty()) return;
        int first = picked.front().tick;
        for (auto& h : picked) first = juce::jmin (first, h.tick);
        for (auto& h : picked) h.tick -= first;
        clipboard() = picked;
    }

    void paste (int at)
    {
        if (clipboard().empty()) return;
        remember();
        setTool (true);
        selection.clear();
        for (auto h : clipboard())
        {
            h.tick += at;
            h.notBefore = 0.0;
            h.epoch = -1;
            if (h.tick >= totalTicks()) continue;
            hits.erase (std::remove (hits.begin(), hits.end(), h), hits.end());
            hits.push_back (h);
            selection.push_back ({ h.tick, h.note });
        }
        commit();
    }

    void duplicateSelection()
    {
        if (selection.empty()) return;
        int first = totalTicks(), last = 0;
        for (auto& h : hits)
            if (isSelected (h))
            {
                first = juce::jmin (first, h.tick);
                last = juce::jmax (last, h.tick + juce::jmax (h.length, 1));
            }
        // o bloco repetido tem o tamanho da seleção arredondado para tempos inteiros
        const int span = juce::jmax (seqPpq, ((last - first + seqPpq - 1) / seqPpq) * seqPpq);
        const auto kept = clipboard();
        copySelection();
        paste (first + span);
        clipboard() = kept;
    }

    void quantizeSelection()
    {
        const int snap = snapTicks();
        remember();
        const bool all = selection.empty();
        std::vector<DrumHit> result;
        std::vector<Key> keys;
        for (auto h : hits)
        {
            if (all || isSelected (h))
            {
                h.tick = juce::roundToInt (h.tick / (double) snap) * snap % juce::jmax (1, totalTicks());
                if (h.length > 0) h.length = juce::jmax (1, juce::roundToInt (h.length / (double) snap)) * snap;
                if (! all) keys.push_back ({ h.tick, h.note });
            }
            result.erase (std::remove (result.begin(), result.end(), h), result.end());
            result.push_back (h);
        }
        hits = std::move (result);
        selection = keys;
        commit();
    }

    void velocityMouse (const juce::MouseEvent& e)
    {
        const double ppt = pixelsPerTick (velocity.getWidth());
        const double tick = (e.x - labelWidth) / ppt;
        int best = -1;
        double distance = 1e9;
        for (int i = 0; i < (int) hits.size(); ++i)
            if (hits[(size_t) i].note == selectedNote)
                if (const double d = std::abs (hits[(size_t) i].tick - tick); d < distance) { distance = d; best = i; }
        if (best < 0 || distance > juce::jmax (snapTicks() * 0.6, 40.0)) return;
        const float part = juce::jlimit (0.0f, 1.0f, (float) (velocity.getHeight() - 4 - e.y) / (float) (velocity.getHeight() - 8));
        const bool together = isSelected (hits[(size_t) best]);     // nota selecionada: vale para toda a seleção
        for (int i = 0; i < (int) hits.size(); ++i)
        {
            if (i != best && ! (together && isSelected (hits[(size_t) i]))) continue;
            if (showChance) hits[(size_t) i].chance = juce::roundToInt (part * 20.0f) * 5;
            else hits[(size_t) i].velocity = juce::jlimit (1, 127, juce::roundToInt (part * 127.0f));
        }
        if (! showChance) newVelocity = hits[(size_t) best].velocity;
        store();
        roll.repaint();
        velocity.repaint();
    }

    //--------------------------------------------------------------------------
    void doubleLength()
    {
        const int current = strip.seq.barsOf (sceneShown);
        if (current >= 16) return;
        remember();
        const int length = totalTicks();
        const auto original = hits;
        for (auto h : original) { h.tick += length; hits.push_back (h); }
        strip.seq.setBars (sceneShown, current * 2);
        commit();
    }

    void templateMenu()
    {
        juce::PopupMenu menu;
        const auto& list = drumTemplates();
        for (int i = 0; i < (int) list.size(); ++i)
            menu.addItem (juce::String::fromUTF8 (list[(size_t) i].name), [this, i]
            {
                remember();
                selection.clear();
                strip.seq.noteMode = false;
                modeBox.setSelectedItemIndex (0, juce::dontSendNotification);
                strip.seq.beatsPerBar = 4;
                applyTemplate (hits, drumTemplates()[(size_t) i].steps, strip.seq.barsOf (sceneShown));
                commit();
            });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (templates));
    }
    void chooseExport()
    {
        auto start = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Bateria.mid");
        chooser = std::make_unique<juce::FileChooser> (U ("Exportar MIDI"), start, "*.mid");
        juce::Component::SafePointer<DrumRollPanel> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [safe] (const juce::FileChooser& c)
                              {
                                  if (safe == nullptr || c.getResult() == juce::File()) return;
                                  safe->writeMidi (c.getResult().withFileExtension ("mid"));
                              });
    }

    void writeMidi (const juce::File& file)
    {
        juce::MidiMessageSequence track;
        const double bpm = engine.bpm.load();
        track.addEvent (juce::MidiMessage::tempoMetaEvent (juce::roundToInt (60000000.0 / juce::jmax (30.0, bpm))), 0);
        track.addEvent (juce::MidiMessage::timeSignatureMetaEvent (strip.seq.beatsPerBar.load(), 4), 0);
        for (auto& h : hits)
        {
            const int channel = strip.seq.noteMode.load() ? 1 : 10;
            track.addEvent (juce::MidiMessage::noteOn (channel, h.note, (juce::uint8) h.velocity), h.tick);
            track.addEvent (juce::MidiMessage::noteOff (channel, h.note), h.tick + (h.length > 0 ? h.length : seqPpq / 8));
        }
        track.addEvent (juce::MidiMessage::endOfTrack(), totalTicks());
        track.updateMatchedPairs();
        juce::MidiFile midi;
        midi.setTicksPerQuarterNote (seqPpq);
        midi.addTrack (track);
        file.deleteFile();
        if (juce::FileOutputStream out (file); out.openedOk()) midi.writeTo (out);
    }

    void chooseImport()
    {
        auto start = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
        chooser = std::make_unique<juce::FileChooser> (U ("Importar MIDI"), start, "*.mid;*.midi");
        juce::Component::SafePointer<DrumRollPanel> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe] (const juce::FileChooser& c)
                              {
                                  if (safe == nullptr || ! c.getResult().existsAsFile()) return;
                                  safe->readMidi (c.getResult());
                              });
    }

    void readMidi (const juce::File& file)
    {
        juce::FileInputStream in (file);
        juce::MidiFile midi;
        if (! in.openedOk() || ! midi.readFrom (in) || midi.getTimeFormat() <= 0) return;
        const double scale = (double) seqPpq / midi.getTimeFormat();
        std::vector<DrumHit> imported;
        int beatsInBar = 4, onDrumChannel = 0;
        for (int t = 0; t < midi.getNumTracks(); ++t)
            for (auto* ev : *midi.getTrack (t))
            {
                auto& m = ev->message;
                if (m.isNoteOn() && m.getVelocity() > 0)
                {
                    DrumHit hit { juce::roundToInt (m.getTimeStamp() * scale), m.getNoteNumber(), m.getVelocity(), 0 };
                    if (ev->noteOffObject != nullptr)
                        hit.length = juce::jmax (1, juce::roundToInt ((ev->noteOffObject->message.getTimeStamp() - m.getTimeStamp()) * scale));
                    imported.push_back (hit);
                    if (m.getChannel() == 10) ++onDrumChannel;
                }
                else if (m.isTimeSignatureMetaEvent())
                {
                    int numerator = 4, denominator = 4;
                    m.getTimeSignatureInfo (numerator, denominator);
                    beatsInBar = juce::jlimit (2, 7, numerator);
                }
            }
        if (imported.empty()) return;
        int last = 0;
        for (auto& h : imported) last = juce::jmax (last, h.tick);
        const int barTicks = beatsInBar * seqPpq;
        const int count = juce::jlimit (1, 16, last / barTicks + 1);
        std::vector<DrumHit> kept;
        for (auto& h : imported)
            if (h.tick < count * barTicks && std::none_of (kept.begin(), kept.end(), [&h] (const DrumHit& k) { return k == h; }))
                kept.push_back (h);
        remember();
        const bool drums = onDrumChannel * 2 > (int) imported.size();
        if (drums) for (auto& h : kept) h.length = 0;
        strip.seq.noteMode = ! drums;
        modeBox.setSelectedItemIndex (drums ? 0 : 1, juce::dontSendNotification);
        hits = std::move (kept);
        strip.seq.beatsPerBar = beatsInBar;
        strip.seq.setBars (sceneShown, count);
        selection.clear();
        commit();
        scrollToNotes();
    }

    void timerCallback() override
    {
        const float pos = strip.seq.playBeat.load();
        syncRecorded();
        const bool on = strip.seq.running.load();
        auto* patch = engine.activePatch();
        if (patch != nullptr && ! sceneBox.isPopupActive() && sceneBox.getNumItems() < (int) patch->scenes.size()) fillScenes();
        if (on != (play.getButtonText() == U ("■ Parar")) || strip.seq.recording.load() != shownRecording)
        {
            shownRecording = strip.seq.recording.load();
            refreshButtons();
        }
        if (pos != lastPlay) { lastPlay = pos; if (on || pos >= 0.0f) roll.repaint(); }
    }
};
} // namespace cl
