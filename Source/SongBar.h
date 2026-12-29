#pragma once
// Acesso às músicas do Mixer sem sair do Palco: barra de transporte e faixas como canais.
#include "Views.h"

namespace cl
{
// Uma faixa da música carregada, desenhada como um canal do palco.
class SongStrip : public juce::Component
{
public:
    SongStrip (MainComponent& o, TrackInfo& t, int index) : info (t), owner (o)
    {
        gain.target = "vsvol" + juce::String (index);
        mute.target = "vsmute" + juce::String (index);
        solo.target = "vssolo" + juce::String (index);
        gain.setSliderStyle (juce::Slider::LinearVertical);
        gain.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 64, 18);
        setupFader (gain, -60.0, 12.0, 0.0, " dB");
        gain.setSkewFactorFromMidPoint (-12.0);
        gain.setValue (info.gainDb, juce::dontSendNotification);
        gain.getProperties().set ("colour", (int) colours::accent.getARGB());
        gain.onValueChange = [this] { info.gainDb = (float) gain.getValue(); };
        mute.setButtonText ("M");
        solo.setButtonText ("S");
        mute.setColour (juce::TextButton::buttonOnColourId, colours::red);
        solo.setColour (juce::TextButton::buttonOnColourId, colours::amber);
        mute.setClickingTogglesState (true);
        solo.setClickingTogglesState (true);
        mute.setToggleState (info.mute, juce::dontSendNotification);
        solo.setToggleState (info.solo, juce::dontSendNotification);
        mute.onClick = [this] { info.mute = mute.getToggleState(); };
        solo.onClick = [this] { info.solo = solo.getToggleState(); };
        output.setButtonText (route::name (info.output));
        output.setTooltip (U ("Saída de áudio desta faixa: Master, L, R ou uma saída da placa"));
        output.setColour (juce::TextButton::buttonColourId, colours::display);
        output.onClick = [this]
        {
            juce::Component::SafePointer<SongStrip> safe (this);
            outputMenu (info.output, owner.outputCount(), [safe] (int r)
            {
                if (safe == nullptr) return;
                safe->info.output = r;
                safe->output.setButtonText (route::name (r));
            }).showMenuAsync (juce::PopupMenu::Options().withTargetComponent (output));
        };
        equalizer.setTooltip (U ("Equalizador desta faixa"));
        equalizer.onClick = [this] { owner.showEq (info.eq, info.name); };
        addAndMakeVisible (equalizer);
        for (juce::Component* c : { (juce::Component*) &gain, (juce::Component*) &mute,
                                    (juce::Component*) &solo, (juce::Component*) &output })
            addAndMakeVisible (c);
    }

    // acompanha o que foi mudado no Mixer ou por MIDI CC
    void tick()
    {
        if (! gain.isMouseButtonDown()) gain.setValue (info.gainDb, juce::dontSendNotification);
        mute.setToggleState (info.mute, juce::dontSendNotification);
        solo.setToggleState (info.solo, juce::dontSendNotification);
        output.setButtonText (route::name (info.output));
        equalizer.setColour (juce::TextButton::buttonColourId, info.eq.active() ? colours::accent.darker (0.4f) : colours::raised);
        repaint (meter);
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat().reduced (2.0f);
        g.setColour (colours::raised);
        g.fillRoundedRectangle (area, 7.0f);
        g.setColour (colours::accent);
        g.fillRoundedRectangle (area.removeFromTop (5.0f), 2.0f);
        g.setColour (colours::text);
        g.setFont (font (13.0f, true));
        g.drawText (info.name, getLocalBounds().reduced (8, 10).removeFromTop (20), juce::Justification::centred);
        g.setColour (colours::dim);
        g.setFont (font (10.0f, true));
        g.drawText (U ("MÚSICA"), getLocalBounds().reduced (8, 32).removeFromTop (14), juce::Justification::centred);
        drawMeter (g, meter.toFloat(), info.peak, true);
        drawFaderScale (g, gain, scale);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (7);
        area.removeFromTop (46);
        auto last = area.removeFromBottom (22);
        equalizer.setBounds (last.removeFromLeft (30));
        last.removeFromLeft (3);
        output.setBounds (last);
        area.removeFromBottom (4);
        auto buttons = area.removeFromBottom (24);
        mute.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2).reduced (3, 0));
        solo.setBounds (buttons.reduced (3, 0));
        area.removeFromBottom (4);
        meter = area.removeFromRight (10).withTrimmedBottom (20);
        scale = area.removeFromRight (22);
        gain.setBounds (area);
    }

    TrackInfo& info;

private:
    MainComponent& owner;
    Assignable<juce::Slider> gain;
    Assignable<juce::TextButton> mute, solo;
    juce::TextButton output, equalizer { "EQ" };
    juce::Rectangle<int> meter, scale;
};

//==============================================================================
class SongBar : public juce::Component
{
public:
    std::function<void (int)> onSelect;
    std::function<void()> onPlay, onMixer, onTracks;
    std::function<void (juce::Component&)> onSequencer;

    explicit SongBar (Engine& e) : engine (e)
    {
        play.target = "vsplay";
        stop.target = "vsstop";
        play.onClick = [this] { if (onPlay) onPlay(); };
        stop.setButtonText (U ("■"));
        stop.setTooltip (U ("Parar e voltar ao início da música"));
        stop.onClick = [this] { engine.multitrack.stop(); engine.multitrack.seek (0); };
        songs.setTextWhenNothingSelected (U ("Escolha uma música"));
        songs.setTextWhenNoChoicesAvailable (U ("Nenhuma música: abra o Mixer"));
        songs.setWantsKeyboardFocus (false);
        songs.onChange = [this] { if (onSelect) onSelect (songs.getSelectedItemIndex()); };
        faders.setButtonText (U ("Faixas no palco"));
        faders.setClickingTogglesState (true);
        faders.setToggleState (true, juce::dontSendNotification);
        faders.setTooltip (U ("Mostra os volumes das faixas da música ao lado dos instrumentos"));
        faders.onClick = [this] { if (onTracks) onTracks(); };
        sequencer.setButtonText (U ("Sequenciador ▾"));
        sequencer.onClick = [this] { if (onSequencer) onSequencer (sequencer); };
        mixer.setButtonText ("Abrir Mixer");
        mixer.setTooltip (U ("Importar ou separar músicas, linha do tempo, BPM e click"));
        mixer.onClick = [this] { if (onMixer) onMixer(); };
        for (juce::Component* c : { (juce::Component*) &songs, (juce::Component*) &play, (juce::Component*) &stop,
                                    (juce::Component*) &faders, (juce::Component*) &sequencer, (juce::Component*) &mixer })
        {
            c->setWantsKeyboardFocus (false);
            addAndMakeVisible (c);
        }
        update();
    }

    bool showTracks() const { return faders.getToggleState(); }

    void update()
    {
        const auto& list = engine.concert->songs;
        juce::StringArray names;
        int current = -1;
        for (int i = 0; i < (int) list.size(); ++i)
        {
            names.add (juce::String (i + 1) + "   " + list[(size_t) i]->name);
            if (list[(size_t) i].get() == engine.multitrack.song()) current = i;
        }
        if (names != shown)
        {
            shown = names;
            songs.clear (juce::dontSendNotification);
            songs.addItemList (names, 1);
        }
        if (! songs.isPopupActive()) songs.setSelectedItemIndex (current, juce::dontSendNotification);
        play.setButtonText (engine.multitrack.isPlaying() ? U ("❚❚ Pausar") : U ("▶ Música"));
        auto clock = [] (double s) { return juce::String ((int) s / 60) + ":" + juce::String ((int) s % 60).paddedLeft ('0', 2); };
        juce::String next;
        if (auto* song = engine.multitrack.song())
        {
            next = clock (engine.multitrack.getPosition()) + " / " + clock (engine.multitrack.getLength());
            const auto section = song->sectionText (engine.multitrack.getPosition(), engine.beatsPerBar.load());
            if (section.isNotEmpty()) next = section + U ("   ·   ") + next;
            const double bpm = beats::bpmAt (song->timelineBeats(), engine.multitrack.getPosition());
            if (bpm > 0) next += U ("   ·   ") + juce::String (juce::roundToInt (bpm)) + " BPM";
        }
        if (next != info) { info = next; repaint(); }
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (colours::panel);
        g.fillRoundedRectangle (getLocalBounds().toFloat(), 7.0f);
        g.setColour (colours::text);
        g.setFont (font (14.0f, true));
        g.drawText (info, infoArea, juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (6, 5);
        songs.setBounds (area.removeFromLeft (juce::jmin (260, area.getWidth() / 4)));
        area.removeFromLeft (8);
        play.setBounds (area.removeFromLeft (92));
        area.removeFromLeft (4);
        stop.setBounds (area.removeFromLeft (34));
        area.removeFromLeft (10);
        mixer.setBounds (area.removeFromRight (100));
        area.removeFromRight (6);
        sequencer.setBounds (area.removeFromRight (128));
        area.removeFromRight (6);
        faders.setBounds (area.removeFromRight (124));
        infoArea = area;
    }

private:
    Engine& engine;
    juce::ComboBox songs;
    Assignable<juce::TextButton> play, stop;
    juce::TextButton faders, sequencer, mixer;
    juce::StringArray shown;
    juce::String info;
    juce::Rectangle<int> infoArea;
};
} // namespace cl
