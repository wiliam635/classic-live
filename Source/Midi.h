#pragma once
// Atribuição de MIDI CC pelo botão direito: o controle diz qual é a sua ação.
#include <juce_gui_basics/juce_gui_basics.h>

namespace cl
{
inline juce::String targetName (const juce::String& t)
{
    auto u = [] (const char* s) { return juce::String::fromUTF8 (s); };
    const juce::String number (t.retainCharacters ("0123456789").getIntValue() + 1);
    if (t == "vsplay" || t == "play") return u ("Tocar/pausar");
    if (t == "vsstop")    return u ("Voltar ao início");
    if (t == "master")    return "Volume geral";
    if (t == "next")      return u ("Próximo patch");
    if (t == "prev")      return "Patch anterior";
    if (t == "nextSet")   return u ("Próximo set");
    if (t == "prevSet")   return "Set anterior";
    if (t == "record")    return "Gravar/parar";
    if (t == "tap")       return "Tap tempo";
    if (t == "metronome") return u ("Metrônomo");
    if (t == "tuner")     return "Afinador";
    if (t == "panic")     return u ("Pânico");
    if (t == "lock")      return "Travar patch";
    if (t == "arrStart")  return "Arranjo: Start/Stop";
    if (t == "arrSync")   return "Arranjo: Sync Start";
    if (t == "arrFill")   return "Arranjo: Fill";
    if (t.startsWith ("arrIntro")) return "Arranjo: Intro " + juce::String::charToString ((juce::juce_wchar) ('A' + t.retainCharacters ("0123456789").getIntValue()));
    if (t.startsWith ("arrMain"))  return "Arranjo: Main " + juce::String::charToString ((juce::juce_wchar) ('A' + t.retainCharacters ("0123456789").getIntValue()));
    if (t.startsWith ("arrEnd"))   return "Arranjo: Ending " + juce::String::charToString ((juce::juce_wchar) ('A' + t.retainCharacters ("0123456789").getIntValue()));
    if (t.startsWith ("snap")) return "Snapshot " + number;
    if (t.startsWith ("aux")) return "Volume do auxiliar " + number;

    const auto where = t.startsWith ("vs") ? juce::String (" da faixa ") : t.startsWith ("g") ? juce::String (" do canal do concerto ")
                     : t.startsWith ("x") ? juce::String (" do auxiliar ") : t.startsWith ("y") ? juce::String (" da faixa do arranjo ") : juce::String (" do canal ");
    return (t.contains ("vol") ? "Volume" : t.contains ("pan") ? "Pan" : t.contains ("mute") ? "Mute" : "Solo") + where + number;
}

struct MidiHost
{
    virtual ~MidiHost() = default;
    virtual void showMidiMenu (juce::Component& control, const juce::String& target) = 0;
};

// Slider ou botão comum que, com `target` preenchido, abre o menu MIDI no clique direito
// (sem mover o controle nem acionar o botão).
template <class Base>
struct Assignable : public Base
{
    using Base::Base;
    juce::String target;

    void mouseDown (const juce::MouseEvent& e) override
    {
        menuClick = target.isNotEmpty() && e.mods.isPopupMenu();
        if (! menuClick) { Base::mouseDown (e); return; }
        if (auto* host = this->template findParentComponentOfClass<MidiHost>())
            host->showMidiMenu (*this, target);
    }
    void mouseDrag (const juce::MouseEvent& e) override { if (! menuClick) Base::mouseDrag (e); }
    void mouseUp (const juce::MouseEvent& e) override   { if (! menuClick) Base::mouseUp (e); }

private:
    bool menuClick = false;
};
} // namespace cl
