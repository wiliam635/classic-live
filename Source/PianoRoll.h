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

//==============================================================================
// Piano roll de bateria: uma linha por peça, uma coluna por passo da grade.
class DrumRollPanel : public juce::Component, private juce::Timer
{
public:
    DrumRollPanel (Engine& e, Strip& s) : engine (e), strip (s)
    {
        strip.seq.drain();
        shownRevision = strip.seq.revision.load();
        hits = strip.seq.copy();
        if (strip.seq.noteMode.load()) selectedNote = hits.empty() ? 60 : hits.front().note;
        buildLanes();

        play.setClickingTogglesState (false);
        play.onClick = [this] { seqToggle (strip); refreshButtons(); };
        addAndMakeVisible (play);
        record.setButtonText (U ("● Gravar"));
        record.setTooltip (U ("Grava o que você tocar, por cima do que já está escrito, ajustado à grade escolhida"));
        record.onClick = [this]
        {
            const bool on = ! strip.seq.recording.load();
            if (on) { syncRecorded(); remember(); strip.seq.quantize = snapTicks(); }
            seqRecord (engine, strip, on);
            refreshButtons();
        };
        addAndMakeVisible (record);

        modeBox.addItemList ({ "Bateria", "Notas" }, 1);
        modeBox.setSelectedItemIndex (strip.seq.noteMode.load() ? 1 : 0, juce::dontSendNotification);
        modeBox.setTooltip (U ("Bateria: uma linha por peça. Notas: teclado completo, com duração da nota, para qualquer instrumento."));
        modeBox.onChange = [this]
        {
            strip.seq.noteMode = modeBox.getSelectedItemIndex() == 1;
            selectedNote = strip.seq.noteMode.load() ? (hits.empty() ? 60 : hits.front().note) : 38;
            buildLanes();
            layoutRoll();
            scrollToNotes();
        };
        addAndMakeVisible (modeBox);
        bars.addItemList ({ "1 compasso", "2 compassos", "4 compassos", "8 compassos" }, 1);
        bars.onChange = [this]
        {
            static const int values[] { 1, 2, 4, 8 };
            strip.seq.bars = values[juce::jlimit (0, 3, bars.getSelectedItemIndex())];
            layoutRoll();
        };
        addAndMakeVisible (bars);
        for (int b = 2; b <= 7; ++b) beats.addItem (juce::String (b) + " tempos", b);
        beats.onChange = [this] { strip.seq.beatsPerBar = beats.getSelectedId(); layoutRoll(); };
        addAndMakeVisible (beats);
        grid.addItemList ({ "Grade 1/4", "Grade 1/8", "Grade 1/16", "Grade 1/32", "Grade 1/8 tercina", "Grade 1/16 tercina" }, 1);
        grid.setSelectedItemIndex (2, juce::dontSendNotification);
        grid.onChange = [this] { strip.seq.quantize = snapTicks(); roll.repaint(); velocity.repaint(); };
        addAndMakeVisible (grid);

        for (auto* b : { &templates, &undo, &clear, &doubleIt, &importMidi, &exportMidi })
            addAndMakeVisible (*b);
        templates.setButtonText (U ("Modelos ▾"));
        templates.onClick = [this] { templateMenu(); };
        undo.setButtonText ("Desfazer");
        undo.onClick = [this] { if (! undoStack.empty()) { hits = undoStack.back(); undoStack.pop_back(); commit(); } };
        clear.setButtonText ("Limpar");
        clear.onClick = [this] { remember(); hits.clear(); commit(); };
        doubleIt.setButtonText (U ("Dobrar ×2"));
        doubleIt.setTooltip (U ("Dobra o número de compassos repetindo o que já está escrito"));
        doubleIt.onClick = [this] { doubleLength(); };
        importMidi.setButtonText (U ("Importar MIDI…"));
        importMidi.onClick = [this] { chooseImport(); };
        exportMidi.setButtonText (U ("Exportar MIDI…"));
        exportMidi.onClick = [this] { chooseExport(); };

        const std::pair<juce::Label*, const char*> captions[] { { &modeLabel, "Tipo" }, { &barsLabel, "Tamanho" },
                                                                 { &beatsLabel, "Compasso" }, { &gridLabel, "Encaixe" } };
        for (auto& [label, text] : captions)
        {
            label->setText (U (text), juce::dontSendNotification);
            label->setFont (font (12.0f, true));
            label->setColour (juce::Label::textColourId, colours::dim);
            addAndMakeVisible (*label);
        }
        hint.setText (U ("Bateria: clique escreve, arraste pinta. Notas: arraste para a direita para dar duração. Botão direito ou clique numa nota apaga. Clique no nome da linha para ouvir. Embaixo: intensidade."),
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

        setSize (1040, 600);
        refreshButtons();
        layoutRoll();
        scrollToNotes();
        startTimerHz (30);
    }

    ~DrumRollPanel() override { stopTimer(); }

    void resized() override
    {
        auto area = getLocalBounds().reduced (10);
        auto top = area.removeFromTop (36);
        auto place = [&top] (juce::Component& c, int width, int gap = 6) { c.setBounds (top.removeFromLeft (width)); top.removeFromLeft (gap); };
        place (play, 120);
        place (record, 120, 24);
        place (templates, 130);
        place (doubleIt, 100);
        clear.setBounds (top.removeFromRight (80));
        top.removeFromRight (6);
        undo.setBounds (top.removeFromRight (90));
        area.removeFromTop (8);
        top = area.removeFromTop (28);
        auto field = [&] (juce::Label& label, juce::ComboBox& box, int labelW, int boxW)
        {
            label.setBounds (top.removeFromLeft (labelW));
            box.setBounds (top.removeFromLeft (boxW));
            top.removeFromLeft (18);
        };
        field (modeLabel, modeBox, 40, 110);
        field (barsLabel, bars, 74, 130);
        field (beatsLabel, beats, 66, 100);
        field (gridLabel, grid, 74, 170);
        area.removeFromTop (8);
        auto bottom = area.removeFromBottom (28);
        importMidi.setBounds (bottom.removeFromLeft (130));
        bottom.removeFromLeft (6);
        exportMidi.setBounds (bottom.removeFromLeft (130));
        bottom.removeFromLeft (10);
        hint.setBounds (bottom);
        area.removeFromBottom (6);
        velocity.setBounds (area.removeFromBottom (86));
        area.removeFromBottom (6);
        viewport.setBounds (area);
        layoutRoll();
    }

private:
    static constexpr int labelWidth = 130;
    int rowH() const { return strip.seq.noteMode.load() ? 16 : 22; }

    struct Lane { juce::String name; int note; };
    struct Roll;

    // Posição horizontal de um tick, nas duas faixas (roll e intensidade).
    double pixelsPerTick (int width) const
    {
        const double total = juce::jmax (1, strip.seq.bars.load() * strip.seq.beatsPerBar.load()) * (double) seqPpq;
        return juce::jmax (1, width - labelWidth - 12) / total;
    }
    int snapTicks() const
    {
        static const int v[] { 480, 240, 120, 60, 160, 80 };
        return v[juce::jlimit (0, 5, grid.getSelectedItemIndex())];
    }
    int totalTicks() const { return strip.seq.bars.load() * strip.seq.beatsPerBar.load() * seqPpq; }

    struct Roll : public juce::Component
    {
        DrumRollPanel* owner = nullptr;
        bool painting = false, erasing = false;
        int lastTick = -1, lastLane = -1, sizing = -1, sizingStart = 0;

        void paint (juce::Graphics& g) override { owner->paintRoll (g, *this); }
        void mouseDown (const juce::MouseEvent& e) override { owner->rollMouse (e, true); }
        void mouseDrag (const juce::MouseEvent& e) override { owner->rollMouse (e, false); }
        void mouseUp (const juce::MouseEvent&) override { painting = erasing = false; lastTick = lastLane = -1; sizing = -1; }
    };

    struct VelocityLane : public juce::Component
    {
        DrumRollPanel* owner = nullptr;
        void paint (juce::Graphics& g) override { owner->paintVelocity (g, *this); }
        void mouseDown (const juce::MouseEvent& e) override { owner->velocityMouse (e); }
        void mouseDrag (const juce::MouseEvent& e) override { owner->velocityMouse (e); }
    };

    Engine& engine;
    Strip& strip;
    std::vector<DrumHit> hits;
    std::vector<std::vector<DrumHit>> undoStack;
    std::vector<Lane> lanes;
    int selectedNote = 38, shownRevision = 0;
    bool shownRecording = false;
    int newVelocity = 100;
    float lastPlay = -2.0f;

    juce::TextButton record, play, templates, undo, clear, doubleIt, importMidi, exportMidi;
    juce::ComboBox bars, beats, grid, modeBox;
    juce::Label hint, modeLabel, barsLabel, beatsLabel, gridLabel;
    juce::Viewport viewport;
    Roll roll;
    VelocityLane velocity;
    std::unique_ptr<juce::FileChooser> chooser;

    //--------------------------------------------------------------------------
    void buildLanes()
    {
        lanes.clear();
        if (strip.seq.noteMode.load())
        {
            for (int n = 108; n >= 24; --n) lanes.push_back ({ noteLabel (n) + " (" + juce::String (n) + ")", n });
            return;
        }
        // bateria, do alto para baixo: pratos, chimbais, toms, caixa, bumbo, percussão
        static const int order[] { 49, 57, 52, 55, 53, 51, 59, 46, 42, 44, 50, 48, 47, 45, 43, 41, 40, 38, 37, 39, 36, 35, 54, 56, 58 };
        auto nameOf = [] (int note) -> juce::String
        {
            for (auto& p : DrumMapPanel::pieces())
                if (p.note == note) return juce::String::fromUTF8 (p.name);
            return noteLabel (note) + " (" + juce::String (note) + ")";
        };
        for (int n : order) lanes.push_back ({ nameOf (n), n });
        std::vector<int> extra;
        for (auto& h : hits)
        {
            bool known = false;
            for (auto& l : lanes) known = known || l.note == h.note;
            if (! known && std::find (extra.begin(), extra.end(), h.note) == extra.end()) extra.push_back (h.note);
        }
        std::sort (extra.rbegin(), extra.rend());
        for (int n : extra) lanes.push_back ({ nameOf (n), n });
    }

    void scrollToNotes()
    {
        int top = 0;
        if (strip.seq.noteMode.load())
        {
            int highest = 72;
            if (! hits.empty()) { highest = 0; for (auto& h : hits) highest = juce::jmax (highest, h.note); }
            top = juce::jmax (0, (108 - juce::jmin (108, highest + 6)) * rowH());
        }
        viewport.setViewPosition (0, top);
    }

    void layoutRoll()
    {
        roll.setSize (juce::jmax (200, viewport.getWidth() - viewport.getScrollBarThickness()), (int) lanes.size() * rowH());
        roll.repaint();
        velocity.repaint();
        for (int i = 0; i < bars.getNumItems(); ++i)
        {
            static const int values[] { 1, 2, 4, 8 };
            if (values[i] == strip.seq.bars.load()) bars.setSelectedItemIndex (i, juce::dontSendNotification);
        }
        beats.setSelectedId (strip.seq.beatsPerBar.load(), juce::dontSendNotification);
    }

    // notas que a gravação (ou o controle MIDI) mudou no padrão
    void syncRecorded()
    {
        strip.seq.drain();
        if (const int r = strip.seq.revision.load(); r != shownRevision)
        {
            shownRevision = r;
            hits = strip.seq.copy();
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
    }

    void remember()
    {
        undoStack.push_back (hits);
        if (undoStack.size() > 30) undoStack.erase (undoStack.begin());
    }

    void commit()
    {
        const auto copy = hits;
        strip.seq.edit ([&copy] (std::vector<DrumHit>& h) { h = copy; });
        buildLanes();
        layoutRoll();
    }

    int mapped (int note) const
    {
        if (! strip.drumMapOn) return note;
        const int t = strip.drumMap[(size_t) juce::jlimit (0, 127, note)];
        return t < 0 ? note : t;
    }

    int findHit (int tick, int note) const
    {
        for (int i = 0; i < (int) hits.size(); ++i)
            if (hits[(size_t) i].tick == tick && hits[(size_t) i].note == note) return i;
        return -1;
    }

    //--------------------------------------------------------------------------
    void paintRoll (juce::Graphics& g, Roll& r)
    {
        const int width = r.getWidth();
        const double ppt = pixelsPerTick (width);
        const int perBeat = seqPpq, perBar = strip.seq.beatsPerBar.load() * seqPpq, total = totalTicks();
        g.fillAll (colours::background);
        for (int i = 0; i < (int) lanes.size(); ++i)
        {
            const int y = i * rowH();
            const bool sel = lanes[(size_t) i].note == selectedNote;
            const int semitone = lanes[(size_t) i].note % 12;
            const bool black = strip.seq.noteMode.load() && (semitone == 1 || semitone == 3 || semitone == 6 || semitone == 8 || semitone == 10);
            g.setColour (sel ? colours::raised.brighter (0.1f)
                             : strip.seq.noteMode.load() ? (black ? colours::panel.darker (0.35f) : colours::panel)
                                                         : (i % 2 == 0 ? colours::panel : colours::panel.darker (0.2f)));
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
            if (h.tick >= total) continue;
            int lane = -1;
            for (int i = 0; i < (int) lanes.size(); ++i) if (lanes[(size_t) i].note == h.note) lane = i;
            if (lane < 0) continue;
            const float x = (float) (labelWidth + h.tick * ppt);
            const bool pitched = strip.seq.noteMode.load();
            const float w = pitched ? (float) juce::jmax (5.0, (h.length > 0 ? h.length : snap) * ppt - 1.0)
                                    : (float) juce::jmax (5.0, juce::jmin (snap * ppt - 1.0, 18.0));
            g.setColour (colour.withBrightness (0.55f + 0.45f * (float) h.velocity / 127.0f));
            g.fillRoundedRectangle (x + 1.0f, (float) (lane * rowH() + 2), w, (float) rowH() - 4.0f, 2.5f);
        }
        const float pos = strip.seq.playBeat.load();
        if (strip.seq.running.load() && pos >= 0.0f)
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
        g.drawText (U ("Intensidade: ") + name, 8, 2, labelWidth - 10, height - 4, juce::Justification::centredLeft);
        const int total = totalTicks();
        for (int t = 0; t <= total; t += strip.seq.beatsPerBar.load() * seqPpq)
            g.fillRect (labelWidth + (int) std::lround (t * ppt), 0, 1, height);
        g.setColour (channelColour (strip.colour, 0));
        for (auto& h : hits)
        {
            if (h.note != selectedNote || h.tick >= total) continue;
            const int x = labelWidth + (int) std::lround (h.tick * ppt);
            const int bar = juce::roundToInt ((height - 8) * h.velocity / 127.0f);
            g.fillRect (x, height - 4 - bar, 4, bar);
        }
    }

    //--------------------------------------------------------------------------
    void rollMouse (const juce::MouseEvent& e, bool down)
    {
        if (down) syncRecorded();
        const double ppt = pixelsPerTick (roll.getWidth());
        const int snap = snapTicks();
        const int lane = e.y / rowH();
        if (lane < 0 || lane >= (int) lanes.size()) return;
        if (e.x < labelWidth)
        {
            if (down)
            {
                selectedNote = lanes[(size_t) lane].note;
                strip.previewNote = mapped (selectedNote);
                roll.repaint();
                velocity.repaint();
            }
            return;
        }
        const int raw = (int) std::floor ((e.x - labelWidth) / ppt);
        const int tick = (raw / snap) * snap;
        if (tick < 0 || tick >= totalTicks()) return;
        if (! down && tick == roll.lastTick && lane == roll.lastLane) return;
        roll.lastTick = tick;
        roll.lastLane = lane;
        const int note = lanes[(size_t) lane].note;
        if (strip.seq.noteMode.load())
        {
            noteMouse (e, down, note, tick, snap);
            return;
        }
        const int existing = findHit (tick, note);
        if (down)
        {
            remember();
            roll.erasing = e.mods.isPopupMenu() || existing >= 0;
            roll.painting = ! roll.erasing;
            selectedNote = note;
        }
        if (roll.erasing)
        {
            if (existing >= 0) hits.erase (hits.begin() + existing);
        }
        else if (roll.painting && existing < 0)
        {
            hits.push_back ({ tick, note, newVelocity });
            if (down) strip.previewNote = mapped (note);
        }
        const auto copy = hits;
        strip.seq.edit ([&copy] (std::vector<DrumHit>& h) { h = copy; });
        roll.repaint();
        velocity.repaint();
    }

    // Modo Notas: clicar e arrastar para a direita cria uma nota com a duração arrastada; clicar numa nota apaga.
    int findCovering (int tick, int note, int snap) const
    {
        for (int i = 0; i < (int) hits.size(); ++i)
            if (hits[(size_t) i].note == note && tick >= hits[(size_t) i].tick
                && tick < hits[(size_t) i].tick + juce::jmax (hits[(size_t) i].length, snap))
                return i;
        return -1;
    }

    void noteMouse (const juce::MouseEvent& e, bool down, int note, int tick, int snap)
    {
        if (down)
        {
            remember();
            selectedNote = note;
            const int covering = findCovering (tick, note, snap);
            roll.erasing = e.mods.isPopupMenu() || covering >= 0;
            if (roll.erasing)
            {
                if (covering >= 0) hits.erase (hits.begin() + covering);
            }
            else
            {
                hits.push_back ({ tick, note, newVelocity, snap });
                roll.sizing = (int) hits.size() - 1;
                roll.sizingStart = tick;
                strip.previewNote = mapped (note);
            }
        }
        else if (roll.sizing >= 0 && roll.sizing < (int) hits.size())
            hits[(size_t) roll.sizing].length = juce::jlimit (snap, juce::jmax (snap, totalTicks() - roll.sizingStart), tick - roll.sizingStart + snap);
        else if (roll.erasing)
        {
            if (const int covering = findCovering (tick, note, snap); covering >= 0) hits.erase (hits.begin() + covering);
        }
        const auto copy = hits;
        strip.seq.edit ([&copy] (std::vector<DrumHit>& h) { h = copy; });
        roll.repaint();
        velocity.repaint();
    }

    void velocityMouse (const juce::MouseEvent& e)
    {
        syncRecorded();
        const double ppt = pixelsPerTick (velocity.getWidth());
        const double tick = (e.x - labelWidth) / ppt;
        int best = -1;
        double distance = 1e9;
        for (int i = 0; i < (int) hits.size(); ++i)
            if (hits[(size_t) i].note == selectedNote)
                if (const double d = std::abs (hits[(size_t) i].tick - tick); d < distance) { distance = d; best = i; }
        if (best < 0 || distance > juce::jmax (snapTicks() * 0.6, 40.0)) return;
        const int v = juce::jlimit (1, 127, juce::roundToInt (127.0f * (float) (velocity.getHeight() - 4 - e.y) / (float) (velocity.getHeight() - 8)));
        hits[(size_t) best].velocity = v;
        newVelocity = v;
        const auto copy = hits;
        strip.seq.edit ([&copy] (std::vector<DrumHit>& h) { h = copy; });
        roll.repaint();
        velocity.repaint();
    }

    //--------------------------------------------------------------------------
    void doubleLength()
    {
        const int current = strip.seq.bars.load();
        if (current >= 16) return;
        remember();
        const int length = totalTicks();
        const auto original = hits;
        for (auto h : original) { h.tick += length; hits.push_back (h); }
        strip.seq.bars = current * 2;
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
                strip.seq.noteMode = false;
                modeBox.setSelectedItemIndex (0, juce::dontSendNotification);
                strip.seq.beatsPerBar = 4;
                applyTemplate (hits, drumTemplates()[(size_t) i].steps, strip.seq.bars.load());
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
        strip.seq.bars = count;
        commit();
        scrollToNotes();
    }

    void timerCallback() override
    {
        const float pos = strip.seq.playBeat.load();
        syncRecorded();
        const bool on = strip.seq.running.load();
        if (on != (play.getButtonText() == U ("■ Parar")) || strip.seq.recording.load() != shownRecording)
        {
            shownRecording = strip.seq.recording.load();
            refreshButtons();
        }
        if (pos != lastPlay) { lastPlay = pos; if (on || pos >= 0.0f) roll.repaint(); }
    }
};
} // namespace cl
