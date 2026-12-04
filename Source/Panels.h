#pragma once
// Painéis: EQ e sends do canal, ajustes do patch, mapeamentos MIDI e afinador.
#include "MainComponent.h"
#include "Tuner.h"

namespace cl
{
inline juce::String auxName (int index) { return juce::String::charToString ((juce::juce_wchar) ('A' + index)); }

inline juce::StringArray mappingTargets()
{
    juce::StringArray t { "next", "prev", "nextSet", "prevSet", "master", "panic", "play", "record", "tap", "metronome", "tuner" };
    for (const char* prefix : { "knob", "vol", "pan", "mute", "solo" })
        for (int i = 0; i < 8; ++i)
            t.add (prefix + juce::String (i));
    for (int i = 0; i < numAux; ++i)
        t.add ("aux" + juce::String (i));
    return t;
}

inline juce::String targetName (const juce::String& t)
{
    auto number = [&t] (int skip) { return juce::String (t.substring (skip).getIntValue() + 1); };
    if (t.startsWith ("knob")) return "Knob " + number (4);
    if (t.startsWith ("vol"))  return "Volume do canal " + number (3);
    if (t.startsWith ("pan"))  return "Pan do canal " + number (3);
    if (t.startsWith ("mute")) return "Mute do canal " + number (4);
    if (t.startsWith ("solo")) return "Solo do canal " + number (4);
    if (t.startsWith ("aux"))  return "Volume do auxiliar " + auxName (t.substring (3).getIntValue());
    if (t == "master")    return "Volume geral";
    if (t == "next")      return U ("Próximo patch");
    if (t == "prev")      return "Patch anterior";
    if (t == "nextSet")   return U ("Próximo set");
    if (t == "prevSet")   return "Set anterior";
    if (t == "play")      return U ("Tocar/parar base");
    if (t == "record")    return U ("Gravar/parar");
    if (t == "tap")       return "Tap tempo";
    if (t == "metronome") return U ("Metrônomo");
    if (t == "tuner")     return "Afinador";
    return U ("Pânico");
}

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
        toggle ("Equalizador ligado", s.eqOn, [&s] (bool v) { s.eqOn = v; });
        auto eq = [&s] (std::atomic<float>& target) { return [&s, &target] (double v) { target = (float) v; s.eqOn = true; }; };
        slider ("Corte de graves (Hz)", 20, 600, 1, s.lowCut, eq (s.lowCut));
        slider ("Graves (dB)", -18, 18, 0.1, s.lowDb, eq (s.lowDb));
        slider (U ("Médios (dB)"), -18, 18, 0.1, s.midDb, eq (s.midDb));
        slider (U ("Frequência dos médios"), 200, 8000, 1, s.midHz, eq (s.midHz)).setSkewFactorFromMidPoint (1200);
        slider ("Agudos (dB)", -18, 18, 0.1, s.highDb, eq (s.highDb));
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
class MappingPanel : public juce::Component,
                     private juce::ListBoxModel,
                     private juce::Timer
{
public:
    MappingPanel (Engine& e, std::function<void (juce::String)> learnTarget)
        : engine (e), learn (std::move (learnTarget))
    {
        list.setModel (this);
        list.setRowHeight (34);
        addAndMakeVisible (list);
        for (auto& t : mappingTargets())
            picker.addItem (targetName (t), picker.getNumItems() + 1);
        picker.setSelectedItemIndex (0);
        addAndMakeVisible (picker);
        learnButton.onClick = [this] { learn (mappingTargets()[picker.getSelectedItemIndex()]); };
        addAndMakeVisible (learnButton);
        setSize (720, 420);
        startTimerHz (4);
    }

    ~MappingPanel() override { list.setModel (nullptr); }

    void resized() override
    {
        auto area = getLocalBounds().reduced (10);
        auto bottom = area.removeFromBottom (30);
        learnButton.setBounds (bottom.removeFromRight (240));
        bottom.removeFromRight (8);
        picker.setBounds (bottom);
        area.removeFromBottom (8);
        area.removeFromTop (20);
        list.setBounds (area);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (colours::panel);
        g.setColour (colours::dim);
        g.setFont (font (12.0f, true));
        g.drawText ("CONTROLE", 16, 8, 90, 18, juce::Justification::left);
        g.drawText (U ("AÇÃO"), 116, 8, 200, 18, juce::Justification::left);
        g.drawText (U ("MÍNIMO"), 340, 8, 120, 18, juce::Justification::left);
        g.drawText (U ("MÁXIMO  (menor que o mínimo = invertido)"), 480, 8, 240, 18, juce::Justification::left);
    }

private:
    struct Row : juce::Component
    {
        MappingPanel& panel;
        int index = -1;
        juce::Label cc;
        juce::ComboBox target;
        juce::Slider low { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox },
                     high { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
        juce::TextButton remove { "X" };

        explicit Row (MappingPanel& p) : panel (p)
        {
            for (auto& t : mappingTargets())
                target.addItem (targetName (t), target.getNumItems() + 1);
            low.setRange (0, 1, 0.01);
            high.setRange (0, 1, 0.01);
            target.onChange = [this] { if (auto* m = mapping()) m->target = mappingTargets()[target.getSelectedItemIndex()]; };
            low.onValueChange = [this] { if (auto* m = mapping()) m->low = (float) low.getValue(); };
            high.onValueChange = [this] { if (auto* m = mapping()) m->high = (float) high.getValue(); };
            remove.onClick = [this]
            {
                if (mapping() == nullptr) return;
                auto& list = panel.engine.concert->mappings;
                list.erase (list.begin() + index);
                panel.engine.setMappedControllers (list);
            };
            for (juce::Component* c : { (juce::Component*) &cc, (juce::Component*) &target, (juce::Component*) &low,
                                        (juce::Component*) &high, (juce::Component*) &remove })
                addAndMakeVisible (c);
        }

        Mapping* mapping()
        {
            auto& list = panel.engine.concert->mappings;
            return juce::isPositiveAndBelow (index, (int) list.size()) ? &list[(size_t) index] : nullptr;
        }

        void show (int i)
        {
            index = i;
            if (auto* m = mapping())
            {
                cc.setText ("CC " + juce::String (m->cc), juce::dontSendNotification);
                target.setSelectedItemIndex (mappingTargets().indexOf (m->target), juce::dontSendNotification);
                if (! low.isMouseButtonDown())  low.setValue (m->low, juce::dontSendNotification);
                if (! high.isMouseButtonDown()) high.setValue (m->high, juce::dontSendNotification);
            }
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced (2, 4);
            cc.setBounds (area.removeFromLeft (90));
            target.setBounds (area.removeFromLeft (220));
            area.removeFromLeft (8);
            low.setBounds (area.removeFromLeft (132));
            area.removeFromLeft (8);
            high.setBounds (area.removeFromLeft (160));
            remove.setBounds (area.removeFromRight (28));
        }
    };

    int getNumRows() override { return (int) engine.concert->mappings.size(); }
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override {}
    juce::Component* refreshComponentForRow (int row, bool, juce::Component* existing) override
    {
        auto* component = static_cast<Row*> (existing);
        if (component == nullptr) component = new Row (*this);
        component->setVisible (row < getNumRows());
        component->show (row);
        return component;
    }
    void timerCallback() override { list.updateContent(); }

    Engine& engine;
    std::function<void (juce::String)> learn;
    juce::ListBox list;
    juce::ComboBox picker;
    juce::TextButton learnButton { U ("Aprender controle para esta ação") };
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
} // namespace cl
