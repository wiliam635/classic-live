#pragma once
// Canal do mixer.
#include "MainComponent.h"
#include "VSView.h"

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
// Plug-in do canal: clique abre a janela do VST; clique direito abre as opções.
struct SlotButton : public juce::TextButton
{
    std::function<void()> onMenu;

    void mouseDown (const juce::MouseEvent& e) override
    {
        menuClick = onMenu != nullptr && e.mods.isPopupMenu();
        if (menuClick) onMenu();
        else juce::TextButton::mouseDown (e);
    }
    void mouseDrag (const juce::MouseEvent& e) override { if (! menuClick) juce::TextButton::mouseDrag (e); }
    void mouseUp (const juce::MouseEvent& e) override   { if (! menuClick) juce::TextButton::mouseUp (e); }

private:
    bool menuClick = false;
};

//==============================================================================
class StripView : public juce::Component
{
public:
    static constexpr int width = 128, maxVisibleSlots = 5;

    StripView (MainComponent& o, Patch& p, int i, bool isGlobal, char customScope = 0)
        : owner (o), patch (p), index (i), strip (*p.strips[(size_t) i]), global (isGlobal)
    {
        applyColour();
        name.setButtonText (strip.name);
        name.setTooltip (U ("Opções do canal: teclado, transposição, entrada…"));
        name.onClick = [this] { owner.showStripMenu (patch, index, name); };
        addAndMakeVisible (name);

        eq.setButtonText (strip.isAux ? "Ajustes" : "Sends / MIDI");
        eq.onClick = [this] { owner.showStripPanel (strip, eq); };
        if (! strip.isAux) addAndMakeVisible (eq);

        output.setButtonText (route::name (strip.output));
        output.setTooltip (U ("Saída de áudio deste canal"));
        output.setColour (juce::TextButton::buttonColourId, colours::display);
        output.onClick = [this]
        {
            juce::Component::SafePointer<StripView> safe (this);
            outputMenu (strip.output, owner.outputCount(), [safe] (int r)
            {
                if (safe == nullptr) return;
                safe->strip.output = r;
                safe->output.setButtonText (route::name (r));
            }).showMenuAsync (juce::PopupMenu::Options().withTargetComponent (output));
        };
        addAndMakeVisible (output);

        sequencer.setButtonText ("Sequenciador");
        sequencer.setTooltip (U ("Escrever ou gravar uma sequência para este instrumento"));
        sequencer.onClick = [this] { owner.showRoll (strip); };
        if (! strip.isAux && ! strip.isAudio) addAndMakeVisible (sequencer);
        equalizer.setTooltip (U ("Equalizador paramétrico deste canal, com analisador de espectro"));
        equalizer.onClick = [this] { owner.showEq (strip.eq, strip.name); };
        addAndMakeVisible (equalizer);

        const juce::String scope (strip.isAux ? "x" : customScope != 0 ? juce::String::charToString ((juce::juce_wchar) customScope) : global ? "g" : "");
        gain.target = strip.isAux ? "aux" + juce::String (index) : scope + "vol" + juce::String (index);
        pan.target  = scope + "pan" + juce::String (index);
        mute.target = scope + "mute" + juce::String (index);
        solo.target = scope + "solo" + juce::String (index);

        for (int s = 0; s <= (int) strip.slots.size(); ++s)
        {
            auto* b = slots.add (new SlotButton());
            if (s < (int) strip.slots.size())
            {
                auto& slot = *strip.slots[(size_t) s];
                const bool instrument = ! strip.isAudio && ! strip.isAux && s == 0;
                b->setButtonText ((slot.plugin == nullptr ? U ("⚠ ") : juce::String()) + slot.desc.name);
                b->setColour (juce::TextButton::buttonColourId,
                              slot.plugin == nullptr ? colours::red.darker (0.6f)
                              : slot.bypass ? colours::display
                              : instrument ? colours::green.darker (0.8f) : colours::accent.darker (0.8f));
                b->setTooltip (U ("Clique: abrir o plug-in. Clique direito: bypass, trocar ou remover."));
                b->onMenu = [this, s, b] { owner.showSlotMenu (patch, index, s, *b); };
                b->onClick = [this, s, b]
                {
                    auto& target = *strip.slots[(size_t) s];
                    if (target.plugin != nullptr) owner.openEditor (target, strip.name);
                    else owner.showSlotMenu (patch, index, s, *b); // plug-in não carregado: trocar ou remover
                };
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

        for (juce::Component* c : { (juce::Component*) &pan, (juce::Component*) &gain,
                                    (juce::Component*) &mute, (juce::Component*) &solo })
            addAndMakeVisible (c);
    }

    juce::Colour colour() const { return channelColour (strip.colour, index + (global ? 5 : 0)); }

    void applyColour()
    {
        gain.getProperties().set ("colour", (int) colour().getARGB());
        repaint();
    }

    void tick()
    {
        equalizer.setColour (juce::TextButton::buttonColourId, strip.eq.active() ? colours::accent.darker (0.4f) : colours::raised);
        if ((int) gain.getProperties()["colour"] != (int) colour().getARGB()) applyColour();
        gain.setValue (strip.gainDb, juce::dontSendNotification);
        const bool recording = strip.seq.recording.load(), running = strip.seq.running.load();
        sequencer.setButtonText (recording ? U ("● Gravando") : running ? U ("▶ Sequência") : U ("Sequenciador"));
        sequencer.setColour (juce::TextButton::buttonColourId,
                             recording ? colours::red.darker (0.2f) : running ? colours::green.darker (0.5f) : colours::raised);
        repaint (meter);
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat().reduced (2.0f);
        g.setColour (colours::panel);
        g.fillRoundedRectangle (area, 7.0f);
        const auto tint = colour();
        g.setColour (tint);
        g.fillRoundedRectangle (area.removeFromTop (5.0f), 2.0f);
        // brilho da cor do canal atrás do fader
        const auto glow = gain.getBounds().toFloat().expanded (4.0f, 0.0f);
        g.setGradientFill ({ tint.withAlpha (0.0f), glow.getX(), glow.getY(), tint.withAlpha (0.28f), glow.getX(), glow.getBottom(), false });
        g.fillRoundedRectangle (glow, 6.0f);
        g.setColour (colours::dim);
        g.setFont (font (10.0f));
        g.drawText ("PAN", pan.getX(), pan.getBottom() - 2, pan.getWidth(), 12, juce::Justification::centred);
        drawMeter (g, meter.toFloat(), strip.peak, true);
        drawFaderScale (g, gain, scale);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (7);
        area.removeFromTop (3);
        name.setBounds (area.removeFromTop (24));
        area.removeFromTop (4);
        auto slotArea = area.removeFromTop (juce::jlimit (26, maxVisibleSlots * 24, area.getHeight() - 276));
        viewport.setBounds (slotArea);
        const int w = slotArea.getWidth() - (slots.size() * 24 > slotArea.getHeight() ? 6 : 0);
        list.setSize (w, slots.size() * 24);
        for (int i = 0; i < slots.size(); ++i)
            slots[i]->setBounds (0, i * 24, w, 22);
        eq.setBounds (area.removeFromTop (20));
        area.removeFromTop (3);
        auto tools = area.removeFromTop (22);
        if (sequencer.isVisible())
        {
            equalizer.setBounds (tools.removeFromLeft (34));
            tools.removeFromLeft (3);
            sequencer.setBounds (tools);
        }
        else
            equalizer.setBounds (tools);
        area.removeFromTop (2);
        auto row = area.removeFromTop (46);
        pan.setBounds (row.withSizeKeepingCentre (46, row.getHeight()).withHeight (36));
        output.setBounds (area.removeFromBottom (22));
        area.removeFromBottom (4);
        auto buttons = area.removeFromBottom (24);
        mute.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2).reduced (3, 0));
        solo.setBounds (buttons.reduced (3, 0));
        area.removeFromBottom (4);
        meter = area.removeFromRight (10).withTrimmedBottom (20);
        scale = area.removeFromRight (22);
        gain.setBounds (area);
    }

private:
    MainComponent& owner;
    Patch& patch;
    const int index;
    Strip& strip;
    const bool global;
    juce::TextButton name, eq, output, sequencer, equalizer { "EQ" };
    Assignable<juce::TextButton> mute, solo;
    juce::OwnedArray<SlotButton> slots;
    juce::Component list;
    juce::Viewport viewport;
    Assignable<juce::Slider> pan, gain;
    juce::Rectangle<int> meter, scale;
};
} // namespace cl
