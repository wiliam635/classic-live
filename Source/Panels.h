#pragma once
// Painéis: sends e MIDI do canal, ajustes do patch, afinador.
#include "MainComponent.h"
#include "Tuner.h"

namespace cl
{
inline juce::String auxName (int index) { return juce::String::charToString ((juce::juce_wchar) ('A' + index)); }

//==============================================================================
// Coluna de controles com rótulo à esquerda.
class Form : public juce::Component
{
public:
    void paint (juce::Graphics& g) override
    {
        g.setColour (colours::dim);
        g.setFont (font (13.0f));
        for (int i = 0; i < rows.size(); ++i)
            g.drawText (labels[i], 10, rows[i]->getY(), 150, rows[i]->getHeight(), juce::Justification::centredLeft);
    }

protected:
    juce::Slider& slider (const juce::String& label, double lo, double hi, double step, double value,
                          std::function<void (double)> change)
    {
        auto* s = new juce::Slider (juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
        s->setRange (lo, hi, step);
        s->setTextBoxStyle (juce::Slider::TextBoxRight, false, 62, 22);
        s->setValue (value, juce::dontSendNotification);
        s->onValueChange = [s, change] { change (s->getValue()); };
        add (label, s);
        return *s;
    }

    juce::ComboBox& choice (const juce::String& label, const juce::StringArray& items, int index,
                            std::function<void (int)> change)
    {
        auto* c = new juce::ComboBox();
        c->addItemList (items, 1);
        c->setSelectedItemIndex (index, juce::dontSendNotification);
        c->onChange = [c, change] { change (c->getSelectedItemIndex()); };
        add (label, c);
        return *c;
    }

    void toggle (const juce::String& label, bool value, std::function<void (bool)> change)
    {
        auto* b = new juce::ToggleButton();
        b->setToggleState (value, juce::dontSendNotification);
        b->onClick = [b, change] { change (b->getToggleState()); };
        add (label, b);
    }

    void add (const juce::String& label, juce::Component* c, int height = 26)
    {
        labels.add (label);
        rows.add (owned.add (c));
        addAndMakeVisible (c);
        c->setBounds (165, total + 6, 245, height);
        total += height + 4;
        setSize (420, total + 12);
    }

private:
    juce::OwnedArray<juce::Component> owned;
    juce::Array<juce::Component*> rows;
    juce::StringArray labels;
    int total = 0;
};

class StripPanel : public Form
{
public:
    StripPanel (Strip& s, const Concert& concert)
    {
        if (! s.isAux)
        {
            for (int a = 0; a < juce::jmin (numAux, (int) concert.aux->strips.size()); ++a)
                slider ("Send " + auxName (a) + U (" › ") + concert.aux->strips[(size_t) a]->name, 0, 1, 0.01,
                        s.auxSend[(size_t) a], [&s, a] (double v) { s.auxSend[(size_t) a] = (float) v; });
            choice ("Curva de intensidade", { "Normal", "Leve", "Pesada", "Fixa (100)" }, s.velCurve,
                    [&s] (int i) { s.velCurve = i; });
            toggle (U ("Usar roda de modulação"), s.useMod, [&s] (bool v) { s.useMod = v; });
            toggle ("Usar pitch bend", s.useBend, [&s] (bool v) { s.useBend = v; });
        }
    }
};

class PatchPanel : public Form
{
public:
    PatchPanel (Patch& p, std::function<void()> changed)
    {
        slider ("Program change", -1, 127, 1, p.program, [&p] (double v) { p.program = (int) v; })
            .textFromValueFunction = [] (double v) { return v < 0 ? juce::String ("ordem") : juce::String ((int) v + 1); };
        slider ("Banco (CC 0/32)", -1, 16383, 1, p.bank, [&p] (double v) { p.bank = (int) v; })
            .textFromValueFunction = [] (double v) { return v < 0 ? juce::String ("todos") : juce::String ((int) v); };
        slider (U ("Transposição do patch"), -36, 36, 1, p.transpose, [&p] (double v) { p.transpose = (int) v; });
        slider ("Tempos por compasso", 0, 12, 1, p.beats, [&p] (double v) { p.beats = (int) v; })
            .textFromValueFunction = [] (double v) { return v < 1 ? juce::String ("manter") : juce::String ((int) v); };
        slider ("Andamento (BPM)", 0, 300, 1, p.bpm, [&p] (double v) { p.bpm = v < 30 ? 0.0 : v; })
            .textFromValueFunction = [] (double v) { return v < 30 ? juce::String ("manter") : juce::String ((int) v); };

        static const juce::uint32 palette[] { 0, 0xffd9534f, 0xffe8a33d, 0xff4cae6e, 0xff3d9bff, 0xff9b6dd6 };
        int selected = 0;
        for (int i = 0; i < 6; ++i)
            if (palette[i] == p.colour) selected = i;
        choice ("Cor", { U ("Padrão"), "Vermelho", "Laranja", "Verde", "Azul", "Roxo" }, selected,
                [&p, changed] (int i) { p.colour = palette[juce::jlimit (0, 5, i)]; changed(); });
        toggle ("Cortar o patch anterior", p.instantSilence, [&p] (bool v) { p.instantSilence = v; });
        slider ("Volume da base (dB)", -60, 6, 0.1, p.trackDb, [&p, changed] (double v) { p.trackDb = (float) v; changed(); });
        toggle ("Repetir a base", p.trackLoop, [&p, changed] (bool v) { p.trackLoop = v; changed(); });
        toggle ("Tocar a base ao entrar", p.trackAuto, [&p] (bool v) { p.trackAuto = v; });

        auto* notes = new juce::TextEditor();
        notes->setMultiLine (true);
        notes->setReturnKeyStartsNewLine (true);
        notes->setText (p.notes, false);
        notes->onTextChange = [&p, notes, changed] { p.notes = notes->getText(); changed(); };
        add ("Notas", notes, 90);

        for (auto* child : getChildren())
            if (auto* s = dynamic_cast<juce::Slider*> (child))
                s->updateText();
    }
};

//==============================================================================
class TunerPanel : public juce::Component, private juce::Timer
{
public:
    TunerPanel (Engine& e, int inputs) : engine (e)
    {
        for (int i = 0; i < juce::jmax (1, inputs); ++i)
            input.addItem ("Entrada " + juce::String (i + 1), i + 1);
        input.setSelectedItemIndex (0);
        input.onChange = [this] { engine.tunerInput = input.getSelectedItemIndex(); };
        mute.setToggleState (true, juce::dontSendNotification);
        mute.onClick = [this] { engine.tunerMutes = mute.getToggleState(); };
        addAndMakeVisible (input);
        addAndMakeVisible (mute);
        engine.tunerMutes = true;
        engine.tunerInput = 0;
        setSize (460, 300);
        startTimerHz (12);
    }

    ~TunerPanel() override { engine.tunerInput = -1; }

    void resized() override
    {
        auto bottom = getLocalBounds().reduced (12).removeFromBottom (28);
        input.setBounds (bottom.removeFromLeft (160));
        bottom.removeFromLeft (16);
        mute.setBounds (bottom);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (colours::display);
        const bool inTune = frequency > 0 && std::abs (cents) < 5.0;
        g.setColour (frequency <= 0 ? colours::dim : inTune ? colours::green : colours::text);
        g.setFont (font (96.0f, true));
        g.drawText (frequency > 0 ? juce::MidiMessage::getMidiNoteName (note, true, true, 4) : U ("—"),
                    0, 14, getWidth(), 110, juce::Justification::centred);
        g.setFont (font (16.0f));
        g.drawText (frequency > 0 ? juce::String (frequency, 1) + " Hz   " + (cents > 0 ? "+" : "") + juce::String (juce::roundToInt (cents)) + " cents"
                                  : juce::String ("toque uma nota"), 0, 124, getWidth(), 24, juce::Justification::centred);
        const float left = 40.0f, width = (float) getWidth() - 80.0f;
        g.setColour (colours::line);
        g.fillRoundedRectangle (left, 186.0f, width, 6.0f, 3.0f);
        g.setColour (colours::dim);
        g.fillRect (left + width * 0.5f - 1.0f, 170.0f, 2.0f, 38.0f);
        if (frequency > 0)
        {
            g.setColour (inTune ? colours::green : colours::amber);
            g.fillEllipse (left + width * (float) juce::jlimit (0.0, 1.0, 0.5 + cents / 100.0) - 9.0f, 180.0f, 18.0f, 18.0f);
        }
    }

private:
    void timerCallback() override
    {
        std::vector<float> samples;
        engine.copyTunerSamples (samples);
        // metade da taxa: menos contas, e o bastante para até 1,5 kHz
        std::vector<float> half (samples.size() / 2);
        for (size_t i = 0; i < half.size(); ++i)
            half[i] = 0.5f * (samples[2 * i] + samples[2 * i + 1]);
        frequency = detectPitch (half, engine.sampleRate() * 0.5);
        if (frequency > 0)
        {
            const double exact = 69.0 + 12.0 * std::log2 (frequency / 440.0);
            note = juce::roundToInt (exact);
            cents = (exact - note) * 100.0;
        }
        repaint();
    }

    Engine& engine;
    juce::ComboBox input;
    juce::ToggleButton mute { U ("Silenciar a saída enquanto afina") };
    double frequency = 0, cents = 0;
    int note = 69;
};
//==============================================================================
// Mapa da bateria: para cada peça (bumbo, caixa, chimbal…) diz qual nota o seu VST de bateria espera.
// Os estilos usam as notas do General MIDI; "Aprender" pega a nota da tecla que você tocar.
class DrumMapPanel : public juce::Component, private juce::Timer
{
public:
    struct Piece { const char* name; int note; };
    static const std::vector<Piece>& pieces()
    {
        static const std::vector<Piece> all {
            { "Bumbo", 36 }, { "Bumbo 2", 35 }, { "Caixa", 38 }, { "Caixa 2", 40 }, { "Aro da caixa", 37 }, { "Palma", 39 },
            { "Tom 1 (agudo)", 50 }, { "Tom 2", 48 }, { "Tom 3", 47 }, { "Tom 4", 45 }, { "Tom 5", 43 }, { "Tom 6 (surdo)", 41 },
            { "Chimbal fechado", 42 }, { "Chimbal pedal", 44 }, { "Chimbal aberto", 46 },
            { "Prato de ataque 1", 49 }, { "Prato de ataque 2", 57 }, { "Prato de condução", 51 }, { "Condução 2", 59 },
            { "Sino do prato", 53 }, { "China", 52 }, { "Splash", 55 }, { "Pandeiro", 54 }, { "Cowbell", 56 }, { "Vibraslap", 58 } };
        return all;
    }

    DrumMapPanel (Engine& e, Strip& s) : engine (e), strip (s)
    {
        title.setText (U ("Mapa da bateria: ") + strip.name, juce::dontSendNotification);
        title.setFont (font (15.0f, true));
        addAndMakeVisible (title);
        hint.setText (U ("Os estilos tocam em General MIDI (bumbo 36, caixa 38…). Diga em que nota o seu VST espera cada peça: clique em Aprender e toque a tecla dessa peça, ou use Testar para ouvir."),
                      juce::dontSendNotification);
        hint.setFont (font (12.0f));
        hint.setColour (juce::Label::textColourId, colours::dim);
        hint.setMinimumHorizontalScale (1.0f);
        addAndMakeVisible (hint);
        reset.setButtonText (U ("Voltar ao General MIDI"));
        reset.onClick = [this]
        {
            for (int i = 0; i < 128; ++i) strip.drumMap[(size_t) i] = (signed char) i;
            strip.drumMapOn = false;
            rebuild();
        };
        addAndMakeVisible (reset);

        for (int i = 0; i < (int) pieces().size(); ++i)
        {
            auto* row = rows.add (new Row());
            row->label.setText (juce::String::fromUTF8 (pieces()[(size_t) i].name), juce::dontSendNotification);
            row->label.setFont (font (13.0f));
            row->value.setButtonText ("");
            row->value.onClick = [this, i] { noteMenu (i); };
            row->learn.setButtonText ("Aprender");
            row->learn.setClickingTogglesState (false);
            row->learn.onClick = [this, i] { startLearning (i); };
            row->test.setButtonText ("Testar");
            row->test.onClick = [this, i] { strip.previewNote = target (i); };
            for (juce::Component* c : { (juce::Component*) &row->label, (juce::Component*) &row->value,
                                        (juce::Component*) &row->learn, (juce::Component*) &row->test })
                list.addAndMakeVisible (c);
        }
        viewport.setViewedComponent (&list, false);
        viewport.setScrollBarsShown (true, false);
        addAndMakeVisible (viewport);
        setSize (470, 560);
        rebuild();
        startTimerHz (15);
    }

    ~DrumMapPanel() override { engine.learningNote = false; }

    void resized() override
    {
        auto area = getLocalBounds().reduced (12);
        title.setBounds (area.removeFromTop (24));
        hint.setBounds (area.removeFromTop (48));
        reset.setBounds (area.removeFromBottom (28));
        area.removeFromBottom (8);
        viewport.setBounds (area);
        const int h = 30;
        list.setSize (area.getWidth() - 10, (int) rows.size() * h);
        for (int i = 0; i < rows.size(); ++i)
        {
            auto r = juce::Rectangle<int> (0, i * h, list.getWidth(), h).reduced (0, 2);
            rows[i]->label.setBounds (r.removeFromLeft (140));
            rows[i]->value.setBounds (r.removeFromLeft (92));
            r.removeFromLeft (6);
            rows[i]->learn.setBounds (r.removeFromLeft (80));
            r.removeFromLeft (6);
            rows[i]->test.setBounds (r.removeFromLeft (70));
        }
    }

private:
    struct Row
    {
        juce::Label label;
        juce::TextButton value, learn, test;
    };

    Engine& engine;
    Strip& strip;
    juce::Label title, hint;
    juce::TextButton reset;
    juce::Viewport viewport;
    juce::Component list;
    juce::OwnedArray<Row> rows;
    int learning = -1;

    int target (int piece) const
    {
        const int t = strip.drumMap[(size_t) pieces()[(size_t) piece].note];
        return t < 0 ? pieces()[(size_t) piece].note : t;
    }

    void setTarget (int piece, int note)
    {
        strip.drumMap[(size_t) pieces()[(size_t) piece].note] = (signed char) note;
        bool changed = false;
        for (int i = 0; i < 128; ++i) changed = changed || strip.drumMap[(size_t) i] != i;
        strip.drumMapOn = changed;
        rebuild();
    }

    void noteMenu (int piece)
    {
        juce::PopupMenu menu;
        for (int n = 24; n <= 96; ++n)
            menu.addItem (noteLabel (n) + " (" + juce::String (n) + ")", true, target (piece) == n, [this, piece, n] { setTarget (piece, n); });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (rows[piece]->value).withMaximumNumColumns (4));
    }

    void startLearning (int piece)
    {
        learning = piece;
        engine.learnedNote = -1;
        engine.learningNote = true;
        rebuild();
    }

    void rebuild()
    {
        for (int i = 0; i < rows.size(); ++i)
        {
            rows[i]->value.setButtonText (noteLabel (target (i)) + " (" + juce::String (target (i)) + ")");
            rows[i]->learn.setButtonText (learning == i ? U ("toque a tecla…") : U ("Aprender"));
            rows[i]->learn.setToggleState (learning == i, juce::dontSendNotification);
        }
    }

    void timerCallback() override
    {
        if (learning < 0) return;
        const int note = engine.learnedNote.exchange (-1);
        if (note >= 0)
        {
            const int piece = learning;
            learning = -1;
            setTarget (piece, note);
            strip.previewNote = note;
        }
    }
};

} // namespace cl
