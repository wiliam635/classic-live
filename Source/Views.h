#pragma once
// Canal do mixer, knob de controle e tela de apresentação.
#include "MainComponent.h"

namespace cl
{
inline void drawMeter (juce::Graphics& g, juce::Rectangle<float> area, float peak, bool vertical)
{
    g.setColour (colours::display);
    g.fillRoundedRectangle (area, 2.0f);
    const float db = juce::Decibels::gainToDecibels (peak, -60.0f);
    const float amount = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f);
    g.setColour (db > -1.0f ? colours::red : db > -12.0f ? colours::amber : colours::green);
    if (vertical) g.fillRect (area.removeFromBottom (area.getHeight() * amount));
    else          g.fillRect (area.removeFromLeft (area.getWidth() * amount));
}

inline void setupFader (juce::Slider& s, double min, double max, double def, const char* suffix)
{
    s.setRange (min, max, 0.1);
    s.setDoubleClickReturnValue (true, def);
    s.setTextValueSuffix (suffix);
}

//==============================================================================
class StripView : public juce::Component
{
public:
    static constexpr int width = 128, maxVisibleSlots = 5;

    StripView (MainComponent& o, Patch& p, int i, bool isGlobal)
        : owner (o), patch (p), index (i), strip (*p.strips[(size_t) i]), global (isGlobal)
    {
        name.setButtonText (strip.name);
        name.setTooltip (U ("Opções do canal: teclado, transposição, entrada…"));
        name.onClick = [this] { owner.showStripMenu (patch, index, name); };
        addAndMakeVisible (name);

        eq.setButtonText (strip.isAux ? "EQ" : "EQ / Sends");
        eq.setColour (juce::TextButton::buttonColourId, strip.eqOn ? colours::accent.darker (0.8f) : colours::raised);
        eq.onClick = [this] { owner.showStripPanel (strip, eq); };
        addAndMakeVisible (eq);

        for (int s = 0; s <= (int) strip.slots.size(); ++s)
        {
            auto* b = slots.add (new juce::TextButton());
            if (s < (int) strip.slots.size())
            {
                auto& slot = *strip.slots[(size_t) s];
                const bool instrument = ! strip.isAudio && ! strip.isAux && s == 0;
                b->setButtonText ((slot.plugin == nullptr ? U ("⚠ ") : juce::String()) + slot.desc.name);
                b->setColour (juce::TextButton::buttonColourId,
                              slot.plugin == nullptr ? colours::red.darker (0.6f)
                              : slot.bypass ? colours::display
                              : instrument ? colours::green.darker (0.8f) : colours::accent.darker (0.8f));
                b->onClick = [this, s, b] { owner.showSlotMenu (patch, index, s, *b); };
            }
            else
            {
                b->setButtonText (! strip.isAudio && ! strip.isAux && s == 0 ? U ("+ instrumento") : U ("+ efeito"));
                b->onClick = [this, s, b] { owner.showSlotMenu (patch, index, s, *b); };
            }
            list.addAndMakeVisible (b);
        }
        viewport.setViewedComponent (&list, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (5);
        addAndMakeVisible (viewport);

        send.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        send.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        send.setRange (0.0, 1.0);
        send.setValue (strip.send, juce::dontSendNotification);
        send.setTooltip (U ("Envio para o reverb"));
        send.onValueChange = [this] { strip.send = (float) send.getValue(); };
        pan.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        pan.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        pan.setRange (-1.0, 1.0);
        pan.setDoubleClickReturnValue (true, 0.0);
        pan.setValue (strip.pan, juce::dontSendNotification);
        pan.setTooltip (U ("Pan"));
        pan.onValueChange = [this] { strip.pan = (float) pan.getValue(); };
        gain.setSliderStyle (juce::Slider::LinearVertical);
        gain.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 64, 18);
        setupFader (gain, -60.0, 12.0, 0.0, " dB");
        gain.setSkewFactorFromMidPoint (-12.0);
        gain.setValue (strip.gainDb, juce::dontSendNotification);
        gain.onValueChange = [this] { strip.gainDb = (float) gain.getValue(); };

        mute.setButtonText ("M");
        mute.setClickingTogglesState (true);
        mute.setColour (juce::TextButton::buttonOnColourId, colours::red);
        mute.setToggleState (strip.mute, juce::dontSendNotification);
        mute.onClick = [this] { strip.mute = mute.getToggleState(); };
        solo.setButtonText ("S");
        solo.setClickingTogglesState (true);
        solo.setColour (juce::TextButton::buttonOnColourId, colours::amber);
        solo.setToggleState (strip.solo, juce::dontSendNotification);
        solo.onClick = [this] { strip.solo = solo.getToggleState(); };

        for (juce::Component* c : { (juce::Component*) &send, (juce::Component*) &pan, (juce::Component*) &gain,
                                    (juce::Component*) &mute, (juce::Component*) &solo })
            addAndMakeVisible (c);
    }

    void tick()
    {
        gain.setValue (strip.gainDb, juce::dontSendNotification);
        repaint (meter);
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat().reduced (2.0f);
        g.setColour (colours::panel);
        g.fillRoundedRectangle (area, 7.0f);
        g.setColour (strip.isAux ? juce::Colour (0xff9b6dd6) : global ? colours::amber : strip.isAudio ? colours::accent : colours::green);
        g.fillRoundedRectangle (area.removeFromTop (4.0f), 2.0f);
        g.setColour (colours::dim);
        g.setFont (font (10.0f));
        g.drawText ("REVERB", send.getX(), send.getBottom() - 2, send.getWidth(), 12, juce::Justification::centred);
        g.drawText ("PAN", pan.getX(), pan.getBottom() - 2, pan.getWidth(), 12, juce::Justification::centred);
        drawMeter (g, meter.toFloat(), strip.peak, true);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (7);
        area.removeFromTop (3);
        name.setBounds (area.removeFromTop (24));
        area.removeFromTop (4);
        auto slotArea = area.removeFromTop (juce::jlimit (26, maxVisibleSlots * 24, area.getHeight() - 232));
        viewport.setBounds (slotArea);
        const int w = slotArea.getWidth() - (slots.size() * 24 > slotArea.getHeight() ? 6 : 0);
        list.setSize (w, slots.size() * 24);
        for (int i = 0; i < slots.size(); ++i)
            slots[i]->setBounds (0, i * 24, w, 22);
        eq.setBounds (area.removeFromTop (20));
        area.removeFromTop (3);
        auto row = area.removeFromTop (46);
        send.setBounds (row.removeFromLeft (row.getWidth() / 2).withHeight (36));
        pan.setBounds (row.withHeight (36));
        auto buttons = area.removeFromBottom (24);
        mute.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2).reduced (3, 0));
        solo.setBounds (buttons.reduced (3, 0));
        area.removeFromBottom (4);
        meter = area.removeFromRight (10).withTrimmedBottom (20);
        gain.setBounds (area);
    }

private:
    MainComponent& owner;
    Patch& patch;
    const int index;
    Strip& strip;
    const bool global;
    juce::TextButton name, mute, solo, eq;
    juce::OwnedArray<juce::TextButton> slots;
    juce::Component list;
    juce::Viewport viewport;
    juce::Slider send, pan, gain;
    juce::Rectangle<int> meter;
};

//==============================================================================
class KnobView : public juce::Component
{
public:
    KnobView (MainComponent& o, int i) : owner (o), index (i)
    {
        slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        slider.setRange (0.0, 1.0);
        slider.onValueChange = [this]
        {
            if (auto* p = owner.knobParameter (index))
                p->setValueNotifyingHost ((float) slider.getValue());
        };
        addAndMakeVisible (slider);
        label.setTooltip (U ("Atribuir parâmetro ou controle MIDI"));
        label.onClick = [this] { owner.showKnobMenu (index, label); };
        addAndMakeVisible (label);
    }

    void tick (bool assigning)
    {
        auto* patch = owner.engine.activePatch();
        auto* p = owner.knobParameter (index);
        slider.setEnabled (p != nullptr);
        if (p != nullptr && ! slider.isMouseButtonDown())
            slider.setValue (p->getValue(), juce::dontSendNotification);
        else if (p == nullptr)
            slider.setValue (0.0, juce::dontSendNotification);

        juce::String text = U ("atribuir");
        value.clear();
        if (p != nullptr && patch != nullptr)
        {
            text = patch->knobs[(size_t) index].label;
            value = p->getCurrentValueAsText().substring (0, 12) + " " + p->getLabel();
        }
        label.setButtonText (assigning ? U ("mexa no plug-in…") : text);
        label.setColour (juce::TextButton::buttonColourId, assigning ? colours::amber.darker (0.4f) : colours::raised);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (colours::dim);
        g.setFont (font (12.0f));
        g.drawFittedText (value, getLocalBounds().removeFromBottom (44).removeFromTop (18), juce::Justification::centred, 1);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        label.setBounds (area.removeFromBottom (24).reduced (3, 0));
        area.removeFromBottom (20);
        slider.setBounds (area);
    }

private:
    MainComponent& owner;
    const int index;
    juce::Slider slider;
    juce::TextButton label;
    juce::String value;
};

//==============================================================================
class PerformView : public juce::Component
{
public:
    std::function<void()> onPrevious, onNext, onExit, onPanic;
    juce::String set, name, next;
    int number = 0, total = 0;
    float peak = 0;
    double bpm = 120;

    PerformView()
    {
        auto setup = [this] (juce::TextButton& b, const juce::String& text, std::function<void()>* action)
        {
            b.setButtonText (text);
            b.setWantsKeyboardFocus (false);
            b.onClick = [action] { if (*action) (*action)(); };
            addAndMakeVisible (b);
        };
        setup (previousButton, U ("◀  Anterior"), &onPrevious);
        setup (nextButton, U ("Próximo  ▶"), &onNext);
        setup (exitButton, U ("Voltar à edição (Esc)"), &onExit);
        setup (panicButton, U ("PÂNICO"), &onPanic);
        panicButton.setColour (juce::TextButton::buttonColourId, colours::red.darker (0.5f));
    }

    juce::Rectangle<int> knobArea() const { return { 20, getHeight() - 250, getWidth() - 40, 140 }; }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (colours::display);
        auto area = getLocalBounds().reduced (30).withTrimmedBottom (240).withTrimmedTop (30);
        g.setColour (colours::accent);
        g.setFont (font (26.0f, true));
        g.drawText (set, area.removeFromTop (36), juce::Justification::centred);
        auto bottom = area.removeFromBottom (40);
        g.setColour (colours::text);
        g.setFont (font (juce::jmin (130.0f, (float) area.getHeight() * 0.6f), true));
        g.drawFittedText (name, area, juce::Justification::centred, 2, 0.6f);
        g.setColour (colours::dim);
        g.setFont (font (24.0f));
        g.drawText (next.isEmpty() ? U ("último patch") : U ("a seguir:  ") + next, bottom, juce::Justification::centred);
        g.setFont (font (18.0f, true));
        g.drawText (juce::String (number) + " / " + juce::String (total) + "     " + juce::String (bpm, 0) + " BPM",
                    30, 18, 320, 24, juce::Justification::left);
        drawMeter (g, { (float) getWidth() * 0.3f, (float) getHeight() - 100.0f, (float) getWidth() * 0.4f, 8.0f }, peak, false);
    }

    void resized() override
    {
        auto row = getLocalBounds().reduced (20).removeFromBottom (56);
        previousButton.setBounds (row.removeFromLeft (220));
        nextButton.setBounds (row.removeFromRight (220));
        panicButton.setBounds (row.withSizeKeepingCentre (140, 44));
        exitButton.setBounds (getWidth() - 220, 14, 200, 32);
    }

private:
    juce::TextButton previousButton, nextButton, exitButton, panicButton;
};
} // namespace cl
