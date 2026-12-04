#include "Views.h"

namespace cl
{
namespace
{
constexpr int topHeight = 56, sidebarWidth = 250, displayHeight = 236, keyboardHeight = 76, masterWidth = 168;
const char* const fileSuffix = ".classiclive";

juce::String targetName (const juce::String& t)
{
    if (t.startsWith ("knob")) return "Knob " + juce::String (t.substring (4).getIntValue() + 1);
    if (t.startsWith ("vol"))  return "Volume do canal " + juce::String (t.substring (3).getIntValue() + 1);
    if (t == "master") return "Volume geral";
    if (t == "next")   return U ("Próximo patch");
    if (t == "prev")   return "Patch anterior";
    return U ("Pânico");
}

juce::String noteName (int note) { return juce::MidiMessage::getMidiNoteName (note, true, true, 3); }

struct Overlay : juce::Component
{
    juce::String text;
    void paint (juce::Graphics& g) override
    {
        g.fillAll (colours::display.withAlpha (0.9f));
        g.setColour (colours::text);
        g.setFont (font (22.0f, true));
        g.drawFittedText (text, getLocalBounds().reduced (40), juce::Justification::centred, 3);
    }
};

class EditorWindow : public juce::DocumentWindow
{
public:
    EditorWindow (const juce::String& title, juce::AudioProcessorEditor* editor)
        : juce::DocumentWindow (title, colours::panel, juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (editor, true);
        setResizable (editor->isResizable(), false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }
    void closeButtonPressed() override { setVisible (false); }
};
} // namespace

MainComponent::MainComponent (bool withDevices) : devicesEnabled (withDevices)
{
    juce::LookAndFeel::setDefaultLookAndFeel (&theme);
    setWantsKeyboardFocus (true);

    auto button = [this] (juce::TextButton& b, const juce::String& text, std::function<void()> action)
    {
        b.setButtonText (text);
        b.setWantsKeyboardFocus (false);
        b.onClick = std::move (action);
        addAndMakeVisible (b);
    };

    button (fileButton, U ("Concerto ▾"), [this] { fileMenu(); });
    button (editButton, U ("Editar"), [this] { setPerformMode (false); });
    button (performButton, "Apresentar", [this] { setPerformMode (true); });
    button (midiButton, U ("MIDI ▾"), [this] { midiMenu(); });
    button (pluginsButton, "Buscar plug-ins", [this] { scanPlugins(); });
    button (audioButton, U ("Áudio e MIDI"), [this] { showAudioSettings(); });
    button (metronomeButton, U ("Metrônomo"), [this] { engine.metronome = metronomeButton.getToggleState(); });
    metronomeButton.setClickingTogglesState (true);
    button (tapButton, "Tap", [this]
    {
        const double now = juce::Time::getMillisecondCounterHiRes();
        if (! taps.isEmpty() && now - taps.getLast() > 2000.0) taps.clear();
        taps.add (now);
        if (taps.size() > 5) taps.remove (0);
        if (taps.size() > 1)
            bpmSlider.setValue (60000.0 * (taps.size() - 1) / (taps.getLast() - taps.getFirst()));
    });
    button (panicButton, U ("PÂNICO"), [this] { engine.panic(); keyboardState.reset(); });
    panicButton.setColour (juce::TextButton::buttonColourId, colours::red.darker (0.5f));
    button (keyboardButton, "Teclado", [this] { keyboard.setVisible (keyboardButton.getToggleState()); resized(); });
    keyboardButton.setClickingTogglesState (true);
    keyboardButton.setToggleState (true, juce::dontSendNotification);
    editButton.setToggleState (true, juce::dontSendNotification);

    button (addPatchButton, "+ Patch", [this] { addPatch(); });
    button (addSetButton, "+ Set", [this] { addSet(); });
    button (upButton, U ("▲"), [this] { movePatch (-1); });
    button (downButton, U ("▼"), [this] { movePatch (1); });
    button (addInstrumentButton, "+ Instrumento", [this] { if (auto* p = engine.activePatch()) addChannel (*p, false); });
    button (addAudioButton, U ("+ Entrada de áudio"), [this] { if (auto* p = engine.activePatch()) addChannel (*p, true); });

    bpmSlider.setSliderStyle (juce::Slider::IncDecButtons);
    bpmSlider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 62, 26);
    bpmSlider.setRange (30.0, 300.0, 1.0);
    bpmSlider.setTextValueSuffix (" bpm");
    bpmSlider.setValue (120.0, juce::dontSendNotification);
    bpmSlider.onValueChange = [this]
    {
        engine.bpm = bpmSlider.getValue();
        if (auto* p = engine.activePatch()) if (p->bpm > 0) p->bpm = bpmSlider.getValue();
    };
    addAndMakeVisible (bpmSlider);

    masterSlider.setSliderStyle (juce::Slider::LinearVertical);
    masterSlider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 18);
    setupFader (masterSlider, -60.0, 12.0, 0.0, " dB");
    masterSlider.setSkewFactorFromMidPoint (-12.0);
    masterSlider.onValueChange = [this] { engine.concert->masterDb = (float) masterSlider.getValue(); };
    for (auto* s : { &reverbSizeSlider, &reverbLevelSlider })
    {
        s->setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s->setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        s->setRange (0.0, 1.0);
        addAndMakeVisible (s);
    }
    reverbSizeSlider.onValueChange = [this] { engine.concert->reverbSize = (float) reverbSizeSlider.getValue(); };
    reverbLevelSlider.onValueChange = [this] { engine.concert->reverbLevel = (float) reverbLevelSlider.getValue(); };
    addAndMakeVisible (masterSlider);

    patchList.setModel (this);
    patchList.setRowHeight (30);
    patchList.setWantsKeyboardFocus (false);
    addAndMakeVisible (patchList);

    for (int i = 0; i < numKnobs; ++i)
        addAndMakeVisible (knobs.add (new KnobView (*this, i)));

    mixerView.setViewedComponent (&mixer, false);
    mixerView.setScrollBarsShown (false, true);
    addAndMakeVisible (mixerView);

    keyboard.setLowestVisibleKey (36);
    keyboard.setWantsKeyboardFocus (false);
    keyboard.clearKeyMappings();
    keyboardState.addListener (this);
    addAndMakeVisible (keyboard);

    lastController.fill (0);
    engine.onProgramChange = [this] (int program) { if (! loading) selectIndex (program); };
    engine.onMappedController = [this] (int cc, int value) { applyController (cc, value); };

    if (devicesEnabled)
    {
        juce::PropertiesFile::Options options;
        options.applicationName = "settings";
        options.filenameSuffix = ".xml";
        settings = std::make_unique<juce::PropertiesFile> (Host::dataFolder().getChildFile ("settings.xml"), options);

        auto startAudio = [this]
        {
            auto saved = settings->getXmlValue ("audio");
            const auto error = devices.initialise (2, 2, saved.get(), true);
            if (error.isNotEmpty()) setStatus (U ("Áudio: ") + error);
            if (saved == nullptr)
                for (auto& input : juce::MidiInput::getAvailableDevices())
                    devices.setMidiInputDeviceEnabled (input.identifier, true);
            devices.addAudioCallback (&engine);
            devices.addMidiInputDeviceCallback ({}, &engine);
        };
        juce::Component::SafePointer<MainComponent> safe (this);
        if (juce::RuntimePermissions::isRequired (juce::RuntimePermissions::recordAudio)
            && ! juce::RuntimePermissions::isGranted (juce::RuntimePermissions::recordAudio))
            juce::RuntimePermissions::request (juce::RuntimePermissions::recordAudio,
                                               [safe, startAudio] (bool) { if (safe != nullptr) startAudio(); });
        else
            startAudio();
    }

    newDemoConcert();
    setSize (1280, 800);
    startTimerHz (24);

    if (settings != nullptr)
    {
        const juce::File last (settings->getValue ("lastConcert"));
        if (last.existsAsFile())
        {
            juce::Component::SafePointer<MainComponent> safe (this);
            juce::MessageManager::callAsync ([safe, last] { if (safe != nullptr) safe->openFile (last); });
        }
        // continua a busca até ela ter sido concluída uma vez
        if (! settings->getBoolValue ("scanComplete"))
        {
            juce::Component::SafePointer<MainComponent> safe (this);
            juce::MessageManager::callAsync ([safe] { if (safe != nullptr) safe->scanPlugins(); });
        }
    }
}

MainComponent::~MainComponent()
{
    stopTimer();
    scanner.reset();
    if (devicesEnabled)
    {
        saveSettings();
        devices.removeMidiInputDeviceCallback ({}, &engine);
        devices.removeAudioCallback (&engine);
    }
    keyboardState.removeListener (this);
    clearMixer();
    closeEditors();
    patchList.setModel (nullptr);
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
}

void MainComponent::saveSettings()
{
    if (settings == nullptr) return;
    if (auto xml = devices.createStateXml())
        settings->setValue ("audio", xml.get());
    settings->setValue ("lastConcert", file.getFullPathName());
    settings->saveIfNeeded();
}

//==============================================================================
void MainComponent::newDemoConcert()
{
    auto concert = std::make_unique<Concert>();
    auto set = std::make_unique<Set>();
    set->name = "Set 1";

    auto make = [] (const juce::String& patchName, const juce::String& stripName, int sound, float reverbSend,
                    const juce::String& effect)
    {
        auto patch = std::make_unique<Patch>();
        patch->name = patchName;
        auto strip = std::make_unique<Strip>();
        strip->name = stripName;
        strip->send = reverbSend;

        auto add = [&] (const juce::String& id)
        {
            auto slot = std::make_unique<Slot>();
            slot->desc = BuiltIn::describe (id);
            slot->plugin = createBuiltIn (id);
            strip->slots.push_back (std::move (slot));
        };
        add ("Classic Keys");
        auto& params = strip->slots[0]->plugin->getParameters();
        auto set01 = [&] (int i, float v) { params[i]->setValueNotifyingHost (v); };
        set01 (0, (float) sound / 4.0f);
        if (sound == 2) { set01 (2, params[2]->getValueForText ("0.6")); set01 (3, params[3]->getValueForText ("2.0")); set01 (1, 0.55f); }
        if (effect.isNotEmpty()) add (effect);
        patch->strips.push_back (std::move (strip));

        patch->knobs[0] = { "Brilho", 0, 0, 1 };
        patch->knobs[1] = { "Ataque", 0, 0, 2 };
        patch->knobs[2] = { "Release", 0, 0, 3 };
        if (effect.isNotEmpty()) patch->knobs[3] = { "Efeito", 0, 1, 2 };
        return patch;
    };

    set->patches.push_back (make (U ("Piano Elétrico"), "Keys", 0, 0.25f, {}));
    set->patches.push_back (make (U ("Órgão"), U ("Órgão"), 1, 0.15f, {}));
    set->patches.push_back (make ("Pad Amplo", "Pad", 2, 0.6f, "Classic Delay"));
    concert->sets.push_back (std::move (set));

    file = juce::File();
    install (std::move (concert), 0, 120.0);
}

void MainComponent::install (std::unique_ptr<Concert> concert, int index, double bpm)
{
    clearMixer();
    closeEditors();
    assigningKnob = -1;
    engine.setConcert (std::move (concert));
    engine.prepare (engine.sampleRate(), engine.blockSize());
    engine.bpm = bpm;
    bpmSlider.setValue (bpm, juce::dontSendNotification);
    masterSlider.setValue (engine.concert->masterDb, juce::dontSendNotification);
    reverbSizeSlider.setValue (engine.concert->reverbSize, juce::dontSendNotification);
    reverbLevelSlider.setValue (engine.concert->reverbLevel, juce::dontSendNotification);

    auto all = engine.concert->allPatches();
    if (! all.empty())
        engine.activate (all[(size_t) juce::jlimit (0, (int) all.size() - 1, index)]);
    refresh();
    savedSnapshot = snapshot();
}

juce::String MainComponent::snapshot() const
{
    // o índice do patch ativo não conta como alteração
    return concertToXml (*engine.concert, 0, engine.bpm)->toString();
}

int MainComponent::activeIndex() const
{
    auto all = engine.concert->allPatches();
    for (int i = 0; i < (int) all.size(); ++i)
        if (all[(size_t) i] == engine.activePatch())
            return i;
    return -1;
}

Set* MainComponent::setOf (Patch* patch) const
{
    for (auto& set : engine.concert->sets)
        for (auto& p : set->patches)
            if (p.get() == patch)
                return set.get();
    return nullptr;
}

void MainComponent::selectPatch (Patch* patch)
{
    if (patch == nullptr || patch == engine.activePatch()) return;
    assigningKnob = -1;
    engine.activate (patch);
    bpmSlider.setValue (engine.bpm, juce::dontSendNotification);
    refresh();
}

void MainComponent::selectIndex (int index)
{
    auto all = engine.concert->allPatches();
    if (juce::isPositiveAndBelow (index, (int) all.size()))
        selectPatch (all[(size_t) index]);
}

void MainComponent::step (int delta) { selectIndex (activeIndex() + delta); }

void MainComponent::refresh()
{
    rebuildRows();
    rebuildMixer();
    for (auto* k : knobs) k->tick (false);
    repaint();
}

void MainComponent::rebuildRows()
{
    const juce::ScopedValueSetter<bool> guard (refreshingList, true);
    rows.clear();
    int selected = -1;
    for (int s = 0; s < (int) engine.concert->sets.size(); ++s)
    {
        rows.push_back ({ s, -1 });
        auto& set = *engine.concert->sets[(size_t) s];
        for (int p = 0; p < (int) set.patches.size(); ++p)
        {
            if (set.patches[(size_t) p].get() == engine.activePatch()) selected = (int) rows.size();
            rows.push_back ({ s, p });
        }
    }
    patchList.updateContent();
    if (selected >= 0) patchList.selectRow (selected);
    else patchList.deselectAllRows();
    patchList.repaint();
}

void MainComponent::clearMixer()
{
    strips.clear();
}

void MainComponent::rebuildMixer()
{
    const auto scroll = mixerView.getViewPosition();
    strips.clear();
    if (auto* patch = engine.activePatch())
        for (int i = 0; i < (int) patch->strips.size(); ++i)
            strips.add (new StripView (*this, *patch, i, false));
    auto& global = *engine.concert->global;
    for (int i = 0; i < (int) global.strips.size(); ++i)
        strips.add (new StripView (*this, global, i, true));

    const int height = juce::jmax (100, mixerView.getHeight() - mixerView.getScrollBarThickness());
    mixer.setSize (juce::jmax (1, strips.size() * StripView::width), height);
    for (int i = 0; i < strips.size(); ++i)
    {
        mixer.addAndMakeVisible (strips[i]);
        strips[i]->setBounds (i * StripView::width, 0, StripView::width, height);
    }
    mixerView.setViewPosition (scroll);
}

// Toda alteração que destrói canais ou slots passa por aqui: as vistas saem antes.
void MainComponent::modify (std::function<void()> change)
{
    clearMixer();
    assigningKnob = -1;
    change();
    refresh();
}

void MainComponent::closeEditors()
{
    auto patches = engine.concert->allPatches();
    patches.push_back (engine.concert->global.get());
    for (auto* patch : patches)
        for (auto& strip : patch->strips)
            for (auto& slot : strip->slots)
                slot->window.reset();
}

//==============================================================================
void MainComponent::paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool)
{
    if (! juce::isPositiveAndBelow (row, (int) rows.size())) return;
    const auto r = rows[(size_t) row];
    auto& set = *engine.concert->sets[(size_t) r.set];
    if (r.patch < 0)
    {
        g.fillAll (colours::raised);
        g.setColour (colours::dim);
        g.setFont (font (12.0f, true));
        g.drawText (set.name.toUpperCase(), 10, 0, w - 20, h, juce::Justification::centredLeft);
        return;
    }
    auto* patch = set.patches[(size_t) r.patch].get();
    const bool isActive = patch == engine.activePatch();
    if (isActive) g.fillAll (colours::accent.withAlpha (0.85f));
    auto all = engine.concert->allPatches();
    const int number = (int) (std::find (all.begin(), all.end(), patch) - all.begin()) + 1;
    g.setColour (isActive ? juce::Colours::white : colours::dim);
    g.setFont (font (12.0f));
    g.drawText (juce::String (number), 8, 0, 28, h, juce::Justification::centredLeft);
    g.setColour (isActive ? juce::Colours::white : colours::text);
    g.setFont (font (15.0f, isActive));
    g.drawText (patch->name, 40, 0, w - 46, h, juce::Justification::centredLeft);
}

void MainComponent::selectedRowsChanged (int row)
{
    if (refreshingList || ! juce::isPositiveAndBelow (row, (int) rows.size())) return;
    const auto r = rows[(size_t) row];
    if (r.patch >= 0)
        selectPatch (engine.concert->sets[(size_t) r.set]->patches[(size_t) r.patch].get());
}

void MainComponent::listBoxItemClicked (int row, const juce::MouseEvent& e)
{
    if (! juce::isPositiveAndBelow (row, (int) rows.size())) return;
    const auto r = rows[(size_t) row];
    auto& set = *engine.concert->sets[(size_t) r.set];
    if (e.mods.isPopupMenu() || r.patch < 0)
        patchMenu (set, r.patch < 0 ? nullptr : set.patches[(size_t) r.patch].get());
}

void MainComponent::listBoxItemDoubleClicked (int row, const juce::MouseEvent&)
{
    if (! juce::isPositiveAndBelow (row, (int) rows.size())) return;
    const auto r = rows[(size_t) row];
    if (r.patch < 0) return;
    auto* patch = engine.concert->sets[(size_t) r.set]->patches[(size_t) r.patch].get();
    ask ("Renomear patch", patch->name, [this, patch] (juce::String n) { patch->name = n; refresh(); });
}

void MainComponent::addPatch()
{
    if (engine.concert->sets.empty())
        engine.concert->sets.push_back (std::make_unique<Set>());
    auto* set = setOf (engine.activePatch());
    if (set == nullptr) set = engine.concert->sets.back().get();

    int at = (int) set->patches.size();
    for (int i = 0; i < (int) set->patches.size(); ++i)
        if (set->patches[(size_t) i].get() == engine.activePatch())
            at = i + 1;
    auto patch = std::make_unique<Patch>();
    auto* raw = patch.get();
    set->patches.insert (set->patches.begin() + at, std::move (patch));
    selectPatch (raw);
}

void MainComponent::addSet()
{
    auto set = std::make_unique<Set>();
    set->name = "Set " + juce::String ((int) engine.concert->sets.size() + 1);
    set->patches.push_back (std::make_unique<Patch>());
    auto* raw = set->patches.front().get();
    engine.concert->sets.push_back (std::move (set));
    selectPatch (raw);
}

void MainComponent::movePatch (int delta)
{
    auto& sets = engine.concert->sets;
    for (int s = 0; s < (int) sets.size(); ++s)
        for (int p = 0; p < (int) sets[(size_t) s]->patches.size(); ++p)
        {
            auto& list = sets[(size_t) s]->patches;
            if (list[(size_t) p].get() != engine.activePatch()) continue;
            const int target = p + delta;
            if (juce::isPositiveAndBelow (target, (int) list.size()))
                std::swap (list[(size_t) p], list[(size_t) target]);
            else if (juce::isPositiveAndBelow (s + delta, (int) sets.size()))
            {
                auto moving = std::move (list[(size_t) p]);
                list.erase (list.begin() + p);
                auto& other = sets[(size_t) (s + delta)]->patches;
                other.insert (delta > 0 ? other.begin() : other.end(), std::move (moving));
            }
            refresh();
            return;
        }
}

void MainComponent::patchMenu (Set& set, Patch* patch)
{
    juce::PopupMenu menu;
    Set* s = &set;
    if (patch != nullptr)
    {
        menu.addItem ("Renomear patch", [this, patch]
        {
            ask ("Renomear patch", patch->name, [this, patch] (juce::String n) { patch->name = n; refresh(); });
        });
        menu.addItem ("Duplicar patch", [this, s, patch]
        {
            auto xml = patchToXml (*patch);
            auto wrapper = std::make_unique<juce::XmlElement> ("classiclive");
            auto* holder = wrapper->createNewChildElement ("set");
            holder->addChildElement (xml.release());
            loading = true;
            loadingText = "Duplicando";
            juce::Component::SafePointer<MainComponent> safe (this);
            loadConcert (host, std::move (wrapper), engine.sampleRate(), engine.blockSize(), {},
                         [safe, s, patch] (std::unique_ptr<Concert> temp, int, double, juce::StringArray)
            {
                if (safe == nullptr) return;
                safe->loading = false;
                auto copy = std::move (temp->sets.front()->patches.front());
                copy->name += U (" (cópia)");
                for (auto& strip : copy->strips)
                    for (auto& slot : strip->slots)
                        safe->engine.prepareSlot (*slot);
                auto* raw = copy.get();
                for (int i = 0; i < (int) s->patches.size(); ++i)
                    if (s->patches[(size_t) i].get() == patch)
                    {
                        s->patches.insert (s->patches.begin() + i + 1, std::move (copy));
                        safe->selectPatch (raw);
                        break;
                    }
            });
        });
        menu.addItem (patch->bpm > 0 ? U ("Não mudar o andamento neste patch")
                                     : U ("Guardar o andamento atual neste patch"), [this, patch]
        {
            patch->bpm = patch->bpm > 0 ? 0.0 : engine.bpm.load();
        });
        menu.addItem ("Excluir patch", engine.concert->allPatches().size() > 1, false, [this, s, patch]
        {
            modify ([this, s, patch]
            {
                const int index = activeIndex();
                const bool wasActive = engine.activePatch() == patch;
                engine.forget (patch);
                for (auto it = s->patches.begin(); it != s->patches.end(); ++it)
                    if (it->get() == patch) { s->patches.erase (it); break; }
                if (wasActive)
                {
                    auto all = engine.concert->allPatches();
                    engine.activate (all[(size_t) juce::jlimit (0, (int) all.size() - 1, index)]);
                }
            });
        });
        menu.addSeparator();
    }
    menu.addItem ("Renomear set", [this, s]
    {
        ask ("Renomear set", s->name, [this, s] (juce::String n) { s->name = n; refresh(); });
    });
    menu.addItem ("Excluir set", engine.concert->sets.size() > 1, false, [this, s]
    {
        modify ([this, s]
        {
            for (auto& p : s->patches) engine.forget (p.get());
            auto& sets = engine.concert->sets;
            for (auto it = sets.begin(); it != sets.end(); ++it)
                if (it->get() == s) { sets.erase (it); break; }
            auto all = engine.concert->allPatches();
            if (engine.activePatch() == nullptr && ! all.empty()) engine.activate (all.front());
        });
    });
    menu.showMenuAsync (juce::PopupMenu::Options());
}

//==============================================================================
void MainComponent::choosePlugin (bool instrument, juce::Component& anchorComp,
                                  std::function<void (juce::PluginDescription)> chosen)
{
    juce::PopupMenu menu;
    const juce::StringArray internal = instrument ? juce::StringArray { "Classic Keys" }
                                                  : juce::StringArray { "Classic Delay", "Classic Reverb" };
    for (auto& id : internal)
        menu.addItem (id, [chosen, id] { chosen (BuiltIn::describe (id)); });
    menu.addItem (U ("Abrir arquivo VST3…"), [this, instrument, chosen] { openVst3File (instrument, chosen); });
    menu.addSeparator();

    std::map<juce::String, std::vector<juce::PluginDescription>> byMaker;
    for (auto& d : host.known.getTypes())
        if (d.isInstrument == instrument)
            byMaker[d.manufacturerName.isEmpty() ? "Outros" : d.manufacturerName].push_back (d);

    for (auto& [maker, list] : byMaker)
    {
        juce::PopupMenu sub;
        std::sort (list.begin(), list.end(), [] (auto& a, auto& b) { return a.name.compareNatural (b.name) < 0; });
        for (auto& d : list)
            sub.addItem (d.name + "  (" + (d.pluginFormatName == "AudioUnit" ? "AU" : d.pluginFormatName) + ")",
                         [chosen, d] { chosen (d); });
        menu.addSubMenu (maker, sub);
    }
    if (byMaker.empty())
        menu.addItem (U ("Buscar plug-ins instalados…"), [this] { scanPlugins(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchorComp));
}

void MainComponent::openVst3File (bool instrument, std::function<void (juce::PluginDescription)> chosen)
{
    auto* format = host.formats.getFormat (0);
    for (auto* f : host.formats.getFormats())
        if (f->getName() == "VST3") format = f;
    const auto locations = format->getDefaultLocationsToSearch();
    chooser = std::make_unique<juce::FileChooser> ("Abrir VST3",
        locations.getNumPaths() > 0 ? locations[locations.getNumPaths() > 1 ? 1 : 0] : juce::File(), "*.vst3");
    int flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
   #if JUCE_MAC
    flags |= juce::FileBrowserComponent::canSelectDirectories;   // no Mac o .vst3 é um pacote
   #endif
    chooser->launchAsync (flags, [this, instrument, chosen] (const juce::FileChooser& c)
    {
        if (c.getResult().exists()) scanVst3 (c.getResult(), instrument, chosen);
    });
}

void MainComponent::scanVst3 (const juce::File& target, bool instrument,
                              std::function<void (juce::PluginDescription)> chosen)
{
    if (scanner != nullptr && scanner->isThreadRunning())
    {
        pluginsButton.setButtonText ("Buscar plug-ins");
        scanner.reset();   // interrompe a busca geral; o que já foi achado está gravado
        setStatus (U ("Busca interrompida. Clique em “Buscar plug-ins” depois para continuar."));
    }
    scanner = std::make_unique<PluginScanner> (host, target.getFullPathName());
    loading = true;   // bloqueia a tela até a resposta
    loadingText = "Verificando " + target.getFileName();
    juce::Component::SafePointer<MainComponent> safe (this);
    scanner->onFinished = [safe, instrument, chosen, target] (int, juce::StringArray)
    {
        juce::MessageManager::callAsync ([safe, instrument, chosen, target]
        {
            if (safe == nullptr || safe->scanner == nullptr) return;
            safe->loading = false;
            juce::Array<juce::PluginDescription> matching;
            for (auto& d : safe->scanner->results)
                if (d.isInstrument == instrument)
                    matching.add (d);

            if (matching.size() == 1) { chosen (matching.getFirst()); return; }
            if (matching.size() > 1)   // arquivo com vários plug-ins
            {
                juce::PopupMenu menu;
                for (auto& d : matching)
                    menu.addItem (d.name, [chosen, d] { chosen (d); });
                menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (*safe));
                return;
            }
            const auto message = safe->scanner->results.isEmpty()
                ? U ("O arquivo não respondeu como um plug-in VST3.")
                : instrument ? U ("Este VST3 é um efeito. Use o botão “+ efeito”.")
                             : U ("Este VST3 é um instrumento. Use “+ Instrumento”.");
            juce::AlertWindow::showAsync (juce::MessageBoxOptions::makeOptionsOk (juce::MessageBoxIconType::WarningIcon,
                                              target.getFileName(), message), nullptr);
        });
    };
    scanner->startThread();
}

void MainComponent::addChannel (Patch& patch, bool audio)
{
    auto strip = std::make_unique<Strip>();
    strip->isAudio = audio;
    strip->name = (audio ? U ("Áudio ") : juce::String ("Canal ")) + juce::String ((int) patch.strips.size() + 1);
    auto* raw = strip.get();
    modify ([this, &patch, &strip] { engine.addStrip (patch, std::move (strip)); });
    if (! audio)
    {
        Patch* p = &patch;
        choosePlugin (true, addInstrumentButton, [this, p, raw] (juce::PluginDescription d) { loadSlot (*p, *raw, 0, d, false); });
    }
}

void MainComponent::loadSlot (Patch&, Strip& strip, int index, const juce::PluginDescription& desc, bool replace)
{
    loading = true;
    loadingText = "Abrindo " + desc.name;
    timerCallback();
    Strip* target = &strip;
    juce::Component::SafePointer<MainComponent> safe (this);
    juce::MessageManager::callAsync ([safe, target, index, desc, replace]
    {
        if (safe == nullptr) return;
        safe->host.createSlot (desc, {}, safe->engine.sampleRate(), safe->engine.blockSize(),
                               [safe, target, index, replace, desc] (std::unique_ptr<Slot> slot, juce::String error)
        {
            if (safe == nullptr) return;
            safe->loading = false;
            if (slot->plugin == nullptr)
            {
                juce::AlertWindow::showAsync (juce::MessageBoxOptions::makeOptionsOk (juce::MessageBoxIconType::WarningIcon,
                    U ("Não foi possível abrir ") + desc.name, error), nullptr);
                return;
            }
            auto patches = safe->engine.concert->allPatches();
            patches.push_back (safe->engine.concert->global.get());
            for (auto* patch : patches)
                for (auto& strip : patch->strips)
                    if (strip.get() == target)
                    {
                        safe->modify ([&]
                        {
                            if (replace && index < (int) target->slots.size())
                            {
                                // troca no mesmo lugar; os knobs deste slot deixam de valer
                                safe->engine.removeSlot (*patch, *target, index);
                            }
                            if (index == 0 && ! target->isAudio && target->name.startsWith ("Canal "))
                                target->name = desc.name;
                            safe->engine.insertSlot (*target, index, std::move (slot));
                        });
                        return;
                    }
        });
    });
}

void MainComponent::openEditor (Slot& slot, const juce::String& title)
{
    if (slot.plugin == nullptr) return;
    if (slot.window == nullptr)
    {
        auto* editor = slot.plugin->hasEditor() ? slot.plugin->createEditorAndMakeActive() : nullptr;
        if (editor == nullptr) editor = new juce::GenericAudioProcessorEditor (*slot.plugin);
        slot.window = std::make_unique<EditorWindow> (slot.desc.name + U (" — ") + title, editor);
    }
    slot.window->setVisible (true);
    slot.window->toFront (true);
}

void MainComponent::showSlotMenu (Patch& patch, int stripIndex, int slotIndex, juce::Component& anchorComp)
{
    auto& strip = *patch.strips[(size_t) stripIndex];
    const bool instrument = ! strip.isAudio && slotIndex == 0;
    Patch* p = &patch;
    Strip* s = &strip;
    juce::Component::SafePointer<juce::Component> anchor (&anchorComp);

    if (slotIndex >= (int) strip.slots.size())
    {
        choosePlugin (instrument, anchorComp, [this, p, s, slotIndex] (juce::PluginDescription d) { loadSlot (*p, *s, slotIndex, d, false); });
        return;
    }

    auto& slot = *strip.slots[(size_t) slotIndex];
    juce::PopupMenu menu;
    menu.addItem (U ("Abrir plug-in"), slot.plugin != nullptr, false, [this, s, slotIndex]
    {
        openEditor (*s->slots[(size_t) slotIndex], s->name);
    });
    menu.addItem ("Bypass", true, slot.bypass, [this, s, slotIndex]
    {
        auto& target = *s->slots[(size_t) slotIndex];
        target.bypass = ! target.bypass;
        rebuildMixer();
    });
    menu.addItem (U ("Trocar…"), [this, p, s, slotIndex, instrument, anchor]
    {
        if (anchor != nullptr)
            choosePlugin (instrument, *anchor, [this, p, s, slotIndex] (juce::PluginDescription d) { loadSlot (*p, *s, slotIndex, d, true); });
    });
    menu.addItem ("Remover", ! instrument || strip.slots.size() == 1, false, [this, p, s, slotIndex]
    {
        modify ([this, p, s, slotIndex] { engine.removeSlot (*p, *s, slotIndex); });
    });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchorComp));
}

void MainComponent::showStripMenu (Patch& patch, int stripIndex, juce::Component& anchorComp)
{
    auto& strip = *patch.strips[(size_t) stripIndex];
    Patch* p = &patch;
    Strip* s = &strip;
    juce::PopupMenu menu;
    menu.addItem ("Renomear canal", [this, s]
    {
        ask ("Renomear canal", s->name, [this, s] (juce::String n) { s->name = n; rebuildMixer(); });
    });

    if (strip.isAudio)
    {
        juce::PopupMenu inputs;
        int available = 2;
        if (auto* device = devices.getCurrentAudioDevice())
            available = juce::jmax (1, device->getActiveInputChannels().countNumberOfSetBits());
        for (int i = 0; i < available; ++i)
            inputs.addItem ("Entrada " + juce::String (i + 1), true, ! strip.audioStereo && strip.audioInput == i,
                            [s, i] { s->audioInput = i; s->audioStereo = false; });
        for (int i = 0; i + 1 < available; i += 2)
            inputs.addItem (U ("Estéreo ") + juce::String (i + 1) + "-" + juce::String (i + 2), true,
                            strip.audioStereo && strip.audioInput == i, [s, i] { s->audioInput = i; s->audioStereo = true; });
        menu.addSubMenu (U ("Entrada de áudio"), inputs);
    }

    juce::PopupMenu channel;
    channel.addItem ("Todos", true, strip.midiChannel == 0, [s] { s->midiChannel = 0; });
    for (int c = 1; c <= 16; ++c)
        channel.addItem ("Canal " + juce::String (c), true, strip.midiChannel == c, [s, c] { s->midiChannel = c; });
    menu.addSubMenu ("Canal MIDI", channel);

    auto noteMenu = [] (std::atomic<int>& target)
    {
        juce::PopupMenu m;
        for (int octave = 0; octave <= 10; ++octave)
        {
            juce::PopupMenu notes;
            for (int n = octave * 12; n < juce::jmin (128, octave * 12 + 12); ++n)
                notes.addItem (noteName (n), true, target == n, [&target, n] { target = n; });
            m.addSubMenu (noteName (octave * 12) + " ...", notes);
        }
        return m;
    };
    menu.addSubMenu (U ("Nota mais grave: ") + noteName (strip.keyLow), noteMenu (strip.keyLow));
    menu.addSubMenu (U ("Nota mais aguda: ") + noteName (strip.keyHigh), noteMenu (strip.keyHigh));

    juce::PopupMenu transpose;
    for (int t = 24; t >= -24; --t)
        transpose.addItem ((t > 0 ? "+" : "") + juce::String (t) + (t % 12 == 0 && t != 0 ? U ("  (oitava)") : juce::String()),
                           true, strip.transpose == t, [s, t] { s->transpose = t; });
    menu.addSubMenu (U ("Transposição: ") + juce::String (strip.transpose.load()), transpose);

    juce::PopupMenu velocity;
    const std::pair<int, int> ranges[] { { 1, 127 }, { 1, 63 }, { 64, 127 }, { 1, 90 }, { 91, 127 } };
    for (auto [lo, hi] : ranges)
        velocity.addItem (juce::String (lo) + " a " + juce::String (hi), true, strip.velLow == lo && strip.velHigh == hi,
                          [s, lo = lo, hi = hi] { s->velLow = lo; s->velHigh = hi; });
    menu.addSubMenu (U ("Faixa de intensidade"), velocity);
    menu.addItem ("Usar pedal de sustain", true, strip.sustain, [s] { s->sustain = ! s->sustain; });
    menu.addSeparator();

    const bool isGlobal = p == engine.concert->global.get();
    menu.addItem (isGlobal ? U ("Canal do concerto (sempre ativo)") : U ("Tornar canal do concerto (sempre ativo)"),
                  ! isGlobal, isGlobal, [this, p, stripIndex]
    {
        modify ([this, p, stripIndex]
        {
            if (auto moved = engine.removeStrip (*p, stripIndex))
                engine.addStrip (*engine.concert->global, std::move (moved));
        });
    });
    menu.addItem ("Excluir canal", [this, p, stripIndex]
    {
        modify ([this, p, stripIndex] { engine.removeStrip (*p, stripIndex); });
    });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchorComp));
}

//==============================================================================
juce::AudioProcessorParameter* MainComponent::knobParameter (int index) const
{
    auto* patch = engine.activePatch();
    if (patch == nullptr) return nullptr;
    const auto& knob = patch->knobs[(size_t) index];
    if (! juce::isPositiveAndBelow (knob.strip, (int) patch->strips.size())) return nullptr;
    auto& strip = *patch->strips[(size_t) knob.strip];
    if (! juce::isPositiveAndBelow (knob.slot, (int) strip.slots.size())) return nullptr;
    auto* plugin = strip.slots[(size_t) knob.slot]->plugin.get();
    if (plugin == nullptr || ! juce::isPositiveAndBelow (knob.param, plugin->getParameters().size())) return nullptr;
    return plugin->getParameters()[knob.param];
}

void MainComponent::showKnobMenu (int index, juce::Component& anchorComp)
{
    auto* patch = engine.activePatch();
    if (patch == nullptr) return;
    juce::PopupMenu menu;

    menu.addItem (U ("Atribuir mexendo no plug-in"), ! patch->strips.empty(), assigningKnob == index, [this, index]
    {
        auto* p = engine.activePatch();
        if (p == nullptr) return;
        assignBaseline.clear();
        for (auto& strip : p->strips)
            for (auto& slot : strip->slots)
            {
                std::vector<std::vector<float>>::value_type values;
                if (slot->plugin != nullptr)
                    for (auto* param : slot->plugin->getParameters())
                        values.push_back (param->getValue());
                assignBaseline.push_back ({ values });
            }
        assigningKnob = index;
        setStatus (U ("Abra o plug-in e mexa no controle que este knob deve comandar."));
    });

    juce::PopupMenu bySlot;
    for (int s = 0; s < (int) patch->strips.size(); ++s)
        for (int f = 0; f < (int) patch->strips[(size_t) s]->slots.size(); ++f)
        {
            auto* plugin = patch->strips[(size_t) s]->slots[(size_t) f]->plugin.get();
            if (plugin == nullptr) continue;
            juce::PopupMenu params;
            auto& list = plugin->getParameters();
            for (int i = 0; i < juce::jmin (400, list.size()); ++i)
            {
                const auto name = list[i]->getName (40);
                params.addItem (name, [patch, index, s, f, i, name] { patch->knobs[(size_t) index] = { name, s, f, i }; });
            }
            bySlot.addSubMenu (patch->strips[(size_t) s]->name + U (" › ") + plugin->getName(), params);
        }
    menu.addSubMenu (U ("Escolher parâmetro"), bySlot);
    menu.addItem ("Renomear", patch->knobs[(size_t) index].assigned(), false, [this, patch, index]
    {
        ask ("Nome do knob", patch->knobs[(size_t) index].label,
             [patch, index] (juce::String n) { patch->knobs[(size_t) index].label = n; });
    });
    menu.addItem (U ("Remover atribuição"), patch->knobs[(size_t) index].assigned(), false,
                  [patch, index] { patch->knobs[(size_t) index] = {}; });
    menu.addSeparator();
    const auto target = "knob" + juce::String (index);
    menu.addItem (U ("Aprender controle MIDI"), [this, target] { learn (target); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchorComp));
}

void MainComponent::learn (const juce::String& target)
{
    learnTarget = target;
    engine.learning = true;
    setStatus (U ("Mova no seu controlador o botão para: ") + targetName (target));
}

void MainComponent::midiMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader (U ("Aprender controle MIDI para…"));
    juce::StringArray targets { "next", "prev", "master", "panic" };
    for (int i = 0; i < numKnobs; ++i) targets.add ("knob" + juce::String (i));
    for (int i = 0; i < 8; ++i) targets.add ("vol" + juce::String (i));
    for (auto& t : targets)
    {
        auto found = engine.concert->ccMap.find (t);
        const auto suffix = found != engine.concert->ccMap.end() ? "   [CC " + juce::String (found->second) + "]" : juce::String();
        menu.addItem (targetName (t) + suffix, [this, t] { learn (t); });
    }
    menu.addSeparator();
    menu.addItem (U ("Cancelar aprendizado"), engine.learning.load(), false, [this] { engine.learning = false; setStatus ({}); });
    menu.addItem (U ("Apagar todos os mapeamentos"), ! engine.concert->ccMap.empty(), false, [this]
    {
        engine.concert->ccMap.clear();
        engine.setMappedControllers ({});
    });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (midiButton));
}

void MainComponent::applyController (int cc, int value)
{
    if (loading) return;
    auto& map = engine.concert->ccMap;
    if (engine.learning)
    {
        for (auto it = map.begin(); it != map.end();)
            it = it->second == cc ? map.erase (it) : std::next (it);
        map[learnTarget] = cc;
        engine.learning = false;
        engine.setMappedControllers (map);
        lastController[(size_t) cc] = value;
        setStatus (targetName (learnTarget) + " agora responde ao CC " + juce::String (cc));
        return;
    }

    const bool rising = value >= 64 && lastController[(size_t) cc] < 64;
    lastController[(size_t) cc] = value;
    const float amount = (float) value / 127.0f;
    const float db = juce::jmap (std::sqrt (amount), -60.0f, 6.0f);

    for (auto& [target, number] : map)
    {
        if (number != cc) continue;
        if (target.startsWith ("knob"))
        {
            if (auto* p = knobParameter (target.substring (4).getIntValue()))
                p->setValueNotifyingHost (amount);
        }
        else if (target.startsWith ("vol"))
        {
            const int i = target.substring (3).getIntValue();
            if (auto* patch = engine.activePatch())
                if (i < (int) patch->strips.size())
                    patch->strips[(size_t) i]->gainDb = db;
        }
        else if (target == "master") { engine.concert->masterDb = db; masterSlider.setValue (db, juce::dontSendNotification); }
        else if (target == "next" && rising) step (1);
        else if (target == "prev" && rising) step (-1);
        else if (target == "panic" && rising) engine.panic();
        return;
    }
}

//==============================================================================
void MainComponent::fileMenu()
{
    juce::PopupMenu menu;
    menu.addItem ("Novo concerto", [this] { confirmDiscard ([this] { newConcert(); }); });
    menu.addItem ("Concerto de exemplo", [this] { confirmDiscard ([this] { newDemoConcert(); }); });
    menu.addItem (U ("Abrir…"), [this] { confirmDiscard ([this] { openDialog(); }); });
    menu.addSeparator();
    menu.addItem ("Salvar", [this] { save (false); });
    menu.addItem (U ("Salvar como…"), [this] { save (true); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (fileButton));
}

void MainComponent::newConcert()
{
    auto concert = std::make_unique<Concert>();
    auto set = std::make_unique<Set>();
    set->name = "Set 1";
    set->patches.push_back (std::make_unique<Patch>());
    concert->sets.push_back (std::move (set));
    file = juce::File();
    install (std::move (concert), 0, 120.0);
}

void MainComponent::openDialog()
{
    chooser = std::make_unique<juce::FileChooser> ("Abrir concerto",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), juce::String ("*") + fileSuffix);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& c)
    {
        if (c.getResult().existsAsFile()) openFile (c.getResult());
    });
}

void MainComponent::openFile (const juce::File& f)
{
    if (loading) return;
    auto xml = juce::parseXML (f);
    if (xml == nullptr || ! xml->hasTagName ("classiclive"))
    {
        setStatus (U ("Arquivo de concerto inválido: ") + f.getFileName());
        return;
    }
    loadXml (std::move (xml), f);
}

void MainComponent::loadXml (std::unique_ptr<juce::XmlElement> xml, juce::File source)
{
    loading = true;
    loadingText = "Abrindo " + source.getFileNameWithoutExtension();
    juce::Component::SafePointer<MainComponent> safe (this);
    loadConcert (host, std::move (xml), engine.sampleRate(), engine.blockSize(),
                 [safe] (juce::String text)
                 {
                     if (safe != nullptr) { safe->loadingText = text; safe->timerCallback(); }
                 },
                 [safe, source] (std::unique_ptr<Concert> concert, int index, double bpm, juce::StringArray problems)
                 {
                     if (safe == nullptr) return;
                     safe->loading = false;
                     safe->file = source;
                     safe->install (std::move (concert), index, bpm);
                     if (! problems.isEmpty())
                         juce::AlertWindow::showAsync (juce::MessageBoxOptions::makeOptionsOk (juce::MessageBoxIconType::WarningIcon,
                             U ("Alguns plug-ins não abriram"),
                             problems.joinIntoString ("\n") + U ("\n\nOs ajustes deles foram preservados no concerto.")), nullptr);
                 });
}

void MainComponent::save (bool saveAs, std::function<void()> then)
{
    auto write = [this, then] (juce::File target)
    {
        engine.concert->name = target.getFileNameWithoutExtension();
        auto xml = concertToXml (*engine.concert, activeIndex(), engine.bpm);
        // grava em um temporário e troca, para não corromper o concerto se algo falhar
        juce::TemporaryFile temp (target);
        if (xml->writeTo (temp.getFile()) && temp.overwriteTargetFileWithTemporary())
        {
            file = target;
            savedSnapshot = snapshot();
            setStatus ("Concerto salvo: " + target.getFileName());
            saveSettings();
            repaint();
            if (then) then();
        }
        else
            setStatus (U ("Não foi possível salvar em ") + target.getFullPathName());
    };

    if (! saveAs && file != juce::File()) { write (file); return; }

    chooser = std::make_unique<juce::FileChooser> ("Salvar concerto",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (engine.concert->name + fileSuffix),
        juce::String ("*") + fileSuffix);
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                          | juce::FileBrowserComponent::warnAboutOverwriting,
                          [write] (const juce::FileChooser& c)
    {
        if (c.getResult() != juce::File()) write (c.getResult().withFileExtension (fileSuffix));
    });
}

void MainComponent::confirmDiscard (std::function<void()> proceed)
{
    if (snapshot() == savedSnapshot) { proceed(); return; }
    auto options = juce::MessageBoxOptions()
                       .withTitle (U ("Salvar as alterações?"))
                       .withMessage (U ("O concerto tem alterações não salvas."))
                       .withButton ("Salvar")
                       .withButton (U ("Não salvar"))
                       .withButton ("Cancelar")
                       .withAssociatedComponent (this);
    juce::AlertWindow::showAsync (options, [this, proceed] (int result)
    {
        if (result == 1) save (false, proceed);
        else if (result == 2) proceed();
    });
}

void MainComponent::requestQuit (std::function<void()> quit)
{
    if (loading) { quit(); return; }
    confirmDiscard (std::move (quit));
}

void MainComponent::ask (const juce::String& title, const juce::String& initial,
                         std::function<void (juce::String)> done)
{
    auto* window = new juce::AlertWindow (title, {}, juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor ("value", initial);
    window->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    window->addButton ("Cancelar", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    window->enterModalState (true, juce::ModalCallbackFunction::create ([window, done] (int result)
    {
        const auto text = window->getTextEditorContents ("value").trim();
        if (result == 1 && text.isNotEmpty()) done (text);
    }), true);
}

void MainComponent::scanPlugins()
{
    if (scanner != nullptr && scanner->isThreadRunning()) return;
    scanner = std::make_unique<PluginScanner> (host);
    juce::Component::SafePointer<MainComponent> safe (this);
    scanner->onProgress = [safe] (juce::String name)
    {
        juce::MessageManager::callAsync ([safe, name]
        {
            if (safe == nullptr) return;
            safe->pluginsButton.setButtonText ("Buscando " + name.upToFirstOccurrenceOf (" ", false, false));
            safe->setStatus ("Verificando " + name);
        });
    };
    scanner->onFinished = [safe] (int count, juce::StringArray failed)
    {
        juce::MessageManager::callAsync ([safe, count, failed]
        {
            if (safe == nullptr) return;
            safe->setStatus (juce::String (safe->host.known.getNumTypes()) + " plug-ins na lista"
                             + (failed.isEmpty() ? juce::String()
                                                 : U (" · não responderam: ") + failed.joinIntoString (", ")));
            juce::ignoreUnused (count);
            safe->pluginsButton.setButtonText ("Buscar plug-ins");
            if (safe->settings != nullptr) safe->settings->setValue ("scanComplete", true);
        });
    };
    setStatus (U ("Procurando plug-ins… você pode continuar usando o app."));
    scanner->startThread();
}

void MainComponent::showAudioSettings()
{
    auto* selector = new juce::AudioDeviceSelectorComponent (devices, 0, 32, 2, 2, true, false, true, false);
    selector->setSize (520, 520);
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned (selector);
    options.dialogTitle = U ("Áudio e MIDI");
    options.dialogBackgroundColour = colours::panel;
    options.useNativeTitleBar = true;
    options.resizable = true;
    options.launchAsync();
}

void MainComponent::setStatus (const juce::String& text)
{
    status = text;
    repaint (statusArea);
}

//==============================================================================
void MainComponent::setPerformMode (bool on)
{
    if (on == performing) return;
    performing = on;
    editButton.setToggleState (! on, juce::dontSendNotification);
    performButton.setToggleState (on, juce::dontSendNotification);
    if (on)
    {
        performView = std::make_unique<PerformView>();
        performView->onPrevious = [this] { step (-1); };
        performView->onNext = [this] { step (1); };
        performView->onExit = [this]
        {
            juce::Component::SafePointer<MainComponent> safe (this);
            juce::MessageManager::callAsync ([safe] { if (safe != nullptr) safe->setPerformMode (false); });
        };
        performView->onPanic = [this] { engine.panic(); };
        addAndMakeVisible (*performView);
        for (auto* k : knobs) { performView->addAndMakeVisible (k); }
    }
    else
    {
        for (auto* k : knobs) addAndMakeVisible (k);
        performView.reset();
    }
    resized();
    timerCallback();
    grabKeyboardFocus();
}

bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    if (loading) return true;
    const int code = key.getKeyCode();
    if (key.getModifiers().isCommandDown())
    {
        if (code == 'S') { save (key.getModifiers().isShiftDown()); return true; }
        if (code == 'O') { confirmDiscard ([this] { openDialog(); }); return true; }
        return false;
    }
    // setas, Page Up/Down (pedais viradores de página) e espaço
    if (code == juce::KeyPress::rightKey || code == juce::KeyPress::downKey
        || code == juce::KeyPress::pageDownKey || code == juce::KeyPress::spaceKey) { step (1); return true; }
    if (code == juce::KeyPress::leftKey || code == juce::KeyPress::upKey
        || code == juce::KeyPress::pageUpKey) { step (-1); return true; }
    if (code == juce::KeyPress::escapeKey && performing) { setPerformMode (false); return true; }
    return false;
}

void MainComponent::handleNoteOn (juce::MidiKeyboardState*, int channel, int note, float velocity)
{
    engine.collector.addMessageToQueue (juce::MidiMessage::noteOn (channel, note, velocity)
                                            .withTimeStamp (juce::Time::getMillisecondCounterHiRes() * 0.001));
}

void MainComponent::handleNoteOff (juce::MidiKeyboardState*, int channel, int note, float velocity)
{
    engine.collector.addMessageToQueue (juce::MidiMessage::noteOff (channel, note, velocity)
                                            .withTimeStamp (juce::Time::getMillisecondCounterHiRes() * 0.001));
}

void MainComponent::timerCallback()
{
    // tela de espera durante carregamentos (bloqueia cliques)
    if (loading)
    {
        if (overlay == nullptr)
        {
            overlay = std::make_unique<Overlay>();
            addAndMakeVisible (*overlay);
        }
        overlay->setBounds (getLocalBounds());
        static_cast<Overlay*> (overlay.get())->text = loadingText;
        overlay->toFront (false);
        overlay->repaint();
        return;
    }
    overlay.reset();

    if (assigningKnob >= 0)
        if (auto* patch = engine.activePatch())
        {
            size_t flat = 0;
            for (int s = 0; s < (int) patch->strips.size() && assigningKnob >= 0; ++s)
                for (int f = 0; f < (int) patch->strips[(size_t) s]->slots.size() && assigningKnob >= 0; ++f, ++flat)
                {
                    auto* plugin = patch->strips[(size_t) s]->slots[(size_t) f]->plugin.get();
                    if (plugin == nullptr || flat >= assignBaseline.size()) continue;
                    const auto& before = assignBaseline[flat].front();
                    auto& params = plugin->getParameters();
                    for (int i = 0; i < juce::jmin ((int) before.size(), params.size()); ++i)
                        if (std::abs (params[i]->getValue() - before[(size_t) i]) > 0.02f)
                        {
                            patch->knobs[(size_t) assigningKnob] = { params[i]->getName (40), s, f, i };
                            assigningKnob = -1;
                            setStatus ("Knob atribuído a " + params[i]->getName (40));
                            break;
                        }
                }
        }

    for (int i = 0; i < knobs.size(); ++i)
        knobs[i]->tick (assigningKnob == i);

    if (performView != nullptr)
    {
        auto* patch = engine.activePatch();
        auto* set = setOf (patch);
        auto all = engine.concert->allPatches();
        const int index = activeIndex();
        performView->set = set != nullptr ? set->name : juce::String();
        performView->name = patch != nullptr ? patch->name : juce::String();
        performView->next = index >= 0 && index + 1 < (int) all.size() ? all[(size_t) index + 1]->name : juce::String();
        performView->number = index + 1;
        performView->total = (int) all.size();
        performView->peak = engine.masterPeak;
        performView->bpm = engine.bpm;
        performView->repaint();
    }
    else
    {
        for (auto* s : strips) s->tick();
        repaint (meterArea);
        repaint (statusArea);
    }
}

//==============================================================================
void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    g.setColour (colours::panel);
    g.fillRect (0, 0, getWidth(), topHeight);
    g.fillRect (sidebarArea);
    g.setColour (colours::line);
    g.drawHorizontalLine (topHeight, 0.0f, (float) getWidth());
    g.drawVerticalLine (sidebarArea.getRight(), (float) topHeight, (float) getHeight());

    g.setColour (colours::text);
    g.setFont (font (19.0f, true));
    g.drawText ("CLASSIC", 14, 8, 100, 22, juce::Justification::left);
    g.setColour (colours::accent);
    g.drawText ("LIVE", 14, 28, 100, 22, juce::Justification::left);

    // visor do patch atual
    auto d = displayArea;
    g.setColour (colours::display);
    g.fillRoundedRectangle (d.toFloat(), 9.0f);
    g.setColour (colours::line);
    g.drawRoundedRectangle (d.toFloat(), 9.0f, 1.0f);
    auto header = d.reduced (16, 8).removeFromTop (70);
    auto* patch = engine.activePatch();
    auto* set = setOf (patch);
    g.setColour (colours::dim);
    g.setFont (font (13.0f));
    g.drawText (engine.concert->name + (set != nullptr ? U ("  ›  ") + set->name : juce::String()),
                header.removeFromTop (20), juce::Justification::left);
    g.setColour (colours::text);
    g.setFont (font (38.0f, true));
    g.drawText (patch != nullptr ? U ("") + juce::String (activeIndex() + 1) + "   " + patch->name : juce::String(),
                header, juce::Justification::centredLeft);

    // saída geral
    g.setColour (colours::panel);
    g.fillRoundedRectangle (masterArea.toFloat(), 7.0f);
    g.setColour (colours::dim);
    g.setFont (font (11.0f, true));
    g.drawText ("GERAL", masterArea.withHeight (22), juce::Justification::centred);
    g.setFont (font (10.0f));
    g.drawText ("SALA", reverbSizeSlider.getX(), reverbSizeSlider.getBottom() - 2, reverbSizeSlider.getWidth(), 12, juce::Justification::centred);
    g.drawText ("REVERB", reverbLevelSlider.getX(), reverbLevelSlider.getBottom() - 2, reverbLevelSlider.getWidth(), 12, juce::Justification::centred);
    drawMeter (g, meterArea.toFloat(), engine.masterPeak, true);

    // barra de status
    g.setColour (colours::panel);
    g.fillRect (statusArea);
    g.setColour (colours::dim);
    g.setFont (font (12.0f));
    juce::String right = "CPU " + juce::String (juce::roundToInt (devices.getCpuUsage() * 100.0)) + "%";
    if (auto* device = devices.getCurrentAudioDevice())
        right = device->getName() + U ("  ·  ") + juce::String (device->getCurrentSampleRate() / 1000.0, 1) + " kHz  ·  "
                + juce::String (device->getCurrentBufferSizeSamples()) + " amostras  ·  " + right;
    g.drawText (right, statusArea.reduced (10, 0), juce::Justification::centredRight);
    g.drawText (status, statusArea.reduced (30, 0).withTrimmedRight (340), juce::Justification::centredLeft);

    static int lastActivity = 0;
    static juce::uint32 litUntil = 0;
    if (engine.midiActivity != lastActivity)
    {
        lastActivity = engine.midiActivity;
        litUntil = juce::Time::getMillisecondCounter() + 120;
    }
    g.setColour (juce::Time::getMillisecondCounter() < litUntil ? colours::green : colours::line);
    g.fillEllipse (statusArea.getX() + 10.0f, statusArea.getCentreY() - 5.0f, 10.0f, 10.0f);
}

void MainComponent::resized()
{
    auto area = getLocalBounds();
    if (overlay != nullptr) overlay->setBounds (area);

    auto top = area.removeFromTop (topHeight).reduced (8, 13);
    top.removeFromLeft (84);
    auto place = [&top] (juce::Component& c, int width, int gap = 6)
    {
        c.setBounds (top.removeFromLeft (width));
        top.removeFromLeft (gap);
    };
    place (fileButton, 104, 14);
    place (editButton, 64, 0);
    place (performButton, 94, 14);
    place (midiButton, 70);
    place (pluginsButton, 132);
    place (audioButton, 104);
    panicButton.setBounds (top.removeFromRight (84));
    top.removeFromRight (8);
    keyboardButton.setBounds (top.removeFromRight (74));
    top.removeFromRight (8);
    metronomeButton.setBounds (top.removeFromRight (94));
    top.removeFromRight (6);
    tapButton.setBounds (top.removeFromRight (46));
    top.removeFromRight (6);
    bpmSlider.setBounds (top.removeFromRight (juce::jmin (130, top.getWidth())));

    statusArea = area.removeFromBottom (24);
    sidebarArea = area.removeFromLeft (sidebarWidth);
    auto side = sidebarArea.reduced (8);
    auto buttons = side.removeFromBottom (28);
    addPatchButton.setBounds (buttons.removeFromLeft (80));
    buttons.removeFromLeft (4);
    addSetButton.setBounds (buttons.removeFromLeft (64));
    downButton.setBounds (buttons.removeFromRight (36));
    buttons.removeFromRight (4);
    upButton.setBounds (buttons.removeFromRight (36));
    side.removeFromBottom (6);
    patchList.setBounds (side);

    if (keyboard.isVisible())
        keyboard.setBounds (area.removeFromBottom (keyboardHeight));

    area.reduce (10, 10);
    displayArea = area.removeFromTop (displayHeight);
    area.removeFromTop (8);

    masterArea = area.removeFromRight (masterWidth);
    area.removeFromRight (8);
    auto m = masterArea.reduced (8);
    m.removeFromTop (18);
    auto reverbRow = m.removeFromTop (50);
    reverbSizeSlider.setBounds (reverbRow.removeFromLeft (reverbRow.getWidth() / 2).withHeight (40));
    reverbLevelSlider.setBounds (reverbRow.withHeight (40));
    meterArea = m.removeFromRight (14).withTrimmedBottom (20);
    masterSlider.setBounds (m);

    auto addRow = area.removeFromBottom (28);
    addInstrumentButton.setBounds (addRow.removeFromLeft (130));
    addRow.removeFromLeft (6);
    addAudioButton.setBounds (addRow.removeFromLeft (160));
    area.removeFromBottom (6);
    mixerView.setBounds (area);

    if (performView != nullptr)
    {
        performView->setBounds (getLocalBounds());
        performView->toFront (false);
        auto row = performView->knobArea();
        const int w = row.getWidth() / numKnobs;
        for (auto* k : knobs) k->setBounds (row.removeFromLeft (w));
    }
    else
    {
        auto row = displayArea.reduced (10, 8).withTrimmedTop (74);
        const int w = row.getWidth() / numKnobs;
        for (auto* k : knobs) k->setBounds (row.removeFromLeft (w));
    }
    rebuildMixer();
}
} // namespace cl
