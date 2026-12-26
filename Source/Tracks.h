#pragma once
// Trilhas do sequenciador: todas as sequências do patch ativo e do concerto numa tela só.
#include "PianoRoll.h"

namespace cl
{
class TracksPanel : public juce::Component, public MidiHost, private juce::Timer
{
public:
    std::function<void (Strip&)> onEdit;                                       // abre o piano roll
    std::function<void (juce::Component&, const juce::String&)> onMidiMenu;    // botão direito

    explicit TracksPanel (Engine& e) : engine (e)
    {
        playAll.target = "seqall";
        playAll.onClick = [this] { seqToggleAll (engine); };
        addAndMakeVisible (playAll);
        follow.setButtonText (U ("Tocar e parar junto com este patch"));
        follow.onClick = [this] { if (auto* p = engine.activePatch()) p->seqFollow = follow.getToggleState(); };
        addAndMakeVisible (follow);
        title.setFont (font (15.0f, true));
        addAndMakeVisible (title);
        hint.setText (U ("Cada canal de instrumento é uma trilha. Gravar entra no próximo compasso, com um compasso de contagem se a trilha estiver parada. Botão direito num botão atribui um controle MIDI."),
                      juce::dontSendNotification);
        hint.setFont (font (12.0f));
        hint.setColour (juce::Label::textColourId, colours::dim);
        addAndMakeVisible (hint);
        viewport.setViewedComponent (&list, false);
        viewport.setScrollBarsShown (true, false);
        addAndMakeVisible (viewport);
        setSize (900, 440);
        rebuild();
        startTimerHz (20);
    }

    ~TracksPanel() override { stopTimer(); }

    void showMidiMenu (juce::Component& control, const juce::String& target) override
    {
        if (onMidiMenu) onMidiMenu (control, target);
    }

    void paint (juce::Graphics& g) override { g.fillAll (colours::panel); }

    void resized() override
    {
        auto area = getLocalBounds().reduced (10);
        auto top = area.removeFromTop (28);
        playAll.setBounds (top.removeFromLeft (130));
        top.removeFromLeft (10);
        follow.setBounds (top.removeFromRight (270));
        title.setBounds (top);
        hint.setBounds (area.removeFromBottom (30));
        area.removeFromTop (8);
        viewport.setBounds (area);
        layoutRows();
    }

private:
    struct Row : public juce::Component
    {
        Strip* strip = nullptr;
        juce::String name;
        Assignable<juce::TextButton> play, record, mute, solo, clear;
        juce::TextButton edit;
        juce::Rectangle<int> preview;

        void paint (juce::Graphics& g) override
        {
            g.setColour (colours::raised);
            g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (0.0f, 2.0f), 5.0f);
            g.setColour (colours::text);
            g.setFont (font (13.0f, true));
            g.drawText (name, 8, 0, 140, getHeight(), juce::Justification::centredLeft);
            g.setColour (colours::display);
            g.fillRect (preview);
            const auto hits = strip->seq.copy();
            const double total = strip->seq.lengthBeats() * seqPpq;
            if (total <= 0.0) return;
            int low = 127, high = 0;
            for (auto& h : hits) low = juce::jmin (low, h.note), high = juce::jmax (high, h.note);
            const float span = (float) juce::jmax (1, high - low);
            g.setColour (channelColour (strip->colour, 0).withAlpha (strip->seq.muted.load() ? 0.35f : 1.0f));
            for (auto& h : hits)
            {
                if (h.tick >= total) continue;
                const float x = (float) (preview.getX() + preview.getWidth() * h.tick / total);
                const float w = (float) juce::jmax (2.0, preview.getWidth() * (h.length > 0 ? h.length : 60) / total);
                const float y = (float) preview.getBottom() - 4.0f - (preview.getHeight() - 6.0f) * (float) (h.note - low) / span;
                g.fillRect (x, y, juce::jmin (w, (float) preview.getRight() - x), 2.0f);
            }
            const float pos = strip->seq.playBeat.load();
            if (strip->seq.running.load() && pos >= 0.0f)
            {
                g.setColour (colours::amber);
                g.fillRect (preview.getX() + juce::roundToInt (preview.getWidth() * pos * seqPpq / total), preview.getY(), 2, preview.getHeight());
            }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (6, 7);
            r.removeFromLeft (142);
            edit.setBounds (r.removeFromRight (64));
            r.removeFromRight (6);
            clear.setBounds (r.removeFromRight (64));
            r.removeFromRight (6);
            solo.setBounds (r.removeFromRight (30));
            r.removeFromRight (4);
            mute.setBounds (r.removeFromRight (30));
            r.removeFromRight (6);
            record.setBounds (r.removeFromRight (84));
            r.removeFromRight (6);
            play.setBounds (r.removeFromRight (74));
            r.removeFromRight (8);
            preview = r;
        }
    };

    Engine& engine;
    Patch* shownPatch = nullptr;
    int shownCount = -1;
    Assignable<juce::TextButton> playAll;
    juce::ToggleButton follow;
    juce::Label title, hint;
    juce::Viewport viewport;
    juce::Component list;
    juce::OwnedArray<Row> rows;

    int instrumentCount() const
    {
        int n = 0;
        for (auto* patch : { engine.activePatch(), engine.concert->global.get() })
            if (patch != nullptr)
                for (auto& s : patch->strips)
                    if (! s->isAudio && ! s->isAux) ++n;
        return n;
    }

    void rebuild()
    {
        rows.clear();
        shownPatch = engine.activePatch();
        shownCount = instrumentCount();
        for (auto* patch : { shownPatch, engine.concert->global.get() })
        {
            if (patch == nullptr) continue;
            const bool global = patch == engine.concert->global.get();
            const juce::String scope (global ? "g" : "");
            for (int i = 0; i < (int) patch->strips.size(); ++i)
            {
                auto& strip = *patch->strips[(size_t) i];
                if (strip.isAudio || strip.isAux) continue;
                auto* row = rows.add (new Row());
                Strip* s = &strip;
                row->strip = s;
                row->name = (global ? U ("Concerto: ") : juce::String()) + strip.name;
                const juce::String number (i);
                row->play.target = scope + "seqplay" + number;
                row->record.target = scope + "seqrec" + number;
                row->mute.target = scope + "seqmute" + number;
                row->solo.target = scope + "seqsolo" + number;
                row->clear.target = scope + "seqclear" + number;
                row->play.onClick = [s] { seqToggle (*s); };
                row->record.onClick = [this, s] { seqRecord (engine, *s, ! s->seq.recording.load()); };
                row->mute.setButtonText ("M");
                row->mute.onClick = [s] { s->seq.muted = ! s->seq.muted.load(); };
                row->solo.setButtonText ("S");
                row->solo.onClick = [s] { s->seq.solo = ! s->seq.solo.load(); };
                row->clear.setButtonText ("Limpar");
                row->clear.onClick = [s] { seqClear (*s); };
                row->edit.setButtonText (U ("Editar…"));
                row->edit.onClick = [this, s] { if (onEdit) onEdit (*s); };
                for (juce::Component* c : { (juce::Component*) &row->play, (juce::Component*) &row->record, (juce::Component*) &row->mute,
                                            (juce::Component*) &row->solo, (juce::Component*) &row->clear, (juce::Component*) &row->edit })
                    row->addAndMakeVisible (c);
                list.addAndMakeVisible (row);
            }
        }
        title.setText (shownPatch != nullptr ? U ("Patch: ") + shownPatch->name : juce::String(), juce::dontSendNotification);
        follow.setToggleState (shownPatch != nullptr && shownPatch->seqFollow.load(), juce::dontSendNotification);
        follow.setEnabled (shownPatch != nullptr);
        layoutRows();
        refresh();
    }

    void layoutRows()
    {
        const int h = 46, width = juce::jmax (200, viewport.getWidth() - viewport.getScrollBarThickness());
        list.setSize (width, rows.size() * h);
        for (int i = 0; i < rows.size(); ++i)
            rows[i]->setBounds (0, i * h, width, h);
    }

    static void light (juce::TextButton& b, bool on, juce::Colour colour)
    {
        b.setColour (juce::TextButton::buttonColourId, on ? colour : colours::panel);
    }

    void refresh()
    {
        bool any = false;
        for (auto* row : rows)
        {
            auto& seq = row->strip->seq;
            const bool running = seq.running.load();
            any = any || running;
            row->play.setButtonText (running ? U ("■ Parar") : U ("▶ Tocar"));
            row->record.setButtonText (U ("● Gravar"));
            light (row->play, running, colours::green.darker (0.5f));
            light (row->record, seq.recording.load(), colours::red.darker (0.2f));
            light (row->mute, seq.muted.load(), colours::red.darker (0.4f));
            light (row->solo, seq.solo.load(), colours::amber.darker (0.4f));
            row->repaint();
        }
        playAll.setButtonText (any ? U ("■ Parar tudo") : U ("▶ Tocar tudo"));
    }

    void timerCallback() override
    {
        if (shownPatch != engine.activePatch() || shownCount != instrumentCount()) rebuild();
        else refresh();
    }
};
} // namespace cl
