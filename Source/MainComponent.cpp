#include "Views.h"
#include "Panels.h"
#include "VSView.h"

namespace cl
{
namespace
{
constexpr int topHeight = 56, sidebarWidth = 250, displayHeight = 92, keyboardHeight = 76, masterWidth = 168;
const char* const fileSuffix = ".classiclive";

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

class ToolWindow : public juce::DocumentWindow
{
public:
    ToolWindow (const juce::String& title, juce::Component* content, std::function<void()> closed)
        : juce::DocumentWindow (title, colours::panel, juce::DocumentWindow::closeButton), onClose (std::move (closed))
    {
        setUsingNativeTitleBar (true);
        setContentOwned (content, true);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }
    void closeButtonPressed() override
    {
        // destrói depois, fora da própria chamada
        juce::MessageManager::callAsync (onClose);
    }
    std::function<void()> onClose;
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
    button (stageButton, "Palco", [this] { setVsMode (false); });
    button (vsButton, "VS", [this] { setVsMode (true); });
    stageButton.setToggleState (true, juce::dontSendNotification);
    button (clickButton, U ("▾"), [this] { clickMenu(); });
    clickButton.setTooltip (U ("Saída e volume do metrônomo"));
    button (toolsButton, U ("Ferramentas ▾"), [this] { toolsMenu(); });
    button (settingsButton, "Ajustes do patch", [this] { showPatchSettings(); });
    button (playButton, U ("▶ Base"), [this] { togglePlayback(); });
    button (addAuxButton, "+ Auxiliar", [this] { addAux(); });
    button (audioButton, U ("Áudio e MIDI"), [this] { showAudioSettings(); });
    button (metronomeButton, U ("Metrônomo"), [this] { engine.metronome = metronomeButton.getToggleState(); });
    metronomeButton.setClickingTogglesState (true);
    button (tapButton, "Tap", [this] { tap(); });
    button (panicButton, U ("PÂNICO"), [this] { engine.panic(); keyboardState.reset(); });
    panicButton.setColour (juce::TextButton::buttonColourId, colours::red.darker (0.5f));
    button (keyboardButton, "Teclado", [this] { keyboard.setVisible (keyboardButton.getToggleState()); resized(); });
    keyboardButton.setClickingTogglesState (true);
    keyboardButton.setToggleState (true, juce::dontSendNotification);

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
    addAndMakeVisible (masterSlider);
    masterSlider.target = "master";
    playButton.target = "play";
    metronomeButton.target = "metronome";
    tapButton.target = "tap";
    panicButton.target = "panic";

    patchList.setModel (this);
    patchList.setRowHeight (30);
    patchList.setWantsKeyboardFocus (false);
    addAndMakeVisible (patchList);

    mixerView.setViewedComponent (&mixer, false);
    mixerView.setScrollBarsShown (false, true);
    addAndMakeVisible (mixerView);

    keyboard.setLowestVisibleKey (36);
    keyboard.setWantsKeyboardFocus (false);
    keyboard.clearKeyMappings();
    keyboardState.addListener (this);
    addAndMakeVisible (keyboard);

    lastController.fill (0);
    engine.onProgramChange = [this] (int program) { programChange (program); };
    engine.onMappedController = [this] (int cc, int value) { applyController (cc, value); };

    if (devicesEnabled)
    {
        juce::PropertiesFile::Options options;
        options.applicationName = "settings";
        options.filenameSuffix = ".xml";
        settings = std::make_unique<juce::PropertiesFile> (Host::dataFolder().getChildFile ("settings.xml"), options);

        auto startAudio = [this]
        {
            engine.clickOutput = settings->getIntValue ("clickOutput", route::main);
            engine.clickDb = (float) settings->getDoubleValue ("clickDb", 0.0);
            auto saved = settings->getXmlValue ("audio");
            const auto error = devices.initialise (2, maxOutputs, saved.get(), true);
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

    vsView = std::make_unique<VSView> (engine);
    vsView->outputCount = [this] { return outputCount(); };
    addChildComponent (*vsView);

    newConcert();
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
    tunerWindow.reset();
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

int MainComponent::outputCount() const
{
    if (auto* device = devices.getCurrentAudioDevice())
        return juce::jlimit (2, maxOutputs, device->getActiveOutputChannels().countNumberOfSetBits());
    return 2;
}

void MainComponent::setVsMode (bool on)
{
    closePanel();
    vsMode = on;
    stageButton.setToggleState (! on, juce::dontSendNotification);
    vsButton.setToggleState (on, juce::dontSendNotification);
    vsView->setVisible (on);
    if (on) { vsView->refresh(); vsView->toFront (false); }
    resized();
    grabKeyboardFocus();
}

bool MainComponent::vsReady() const { return vsView->waveformsReady(); }

void MainComponent::showVsDemo()
{
    auto song = std::make_unique<Song>();
    song->name = U ("Exemplo");
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("ClassicLiveDemo");
    folder.createDirectory();
    juce::Random random (7);
    for (const char* name : { "Drum", "Bass", "Guitar", "Piano", "Vox", "Outros" })
    {
        auto info = std::make_unique<TrackInfo>();
        info->name = name;
        const auto file = folder.getChildFile (juce::String (name) + ".wav");
        file.deleteFile();
        juce::AudioBuffer<float> audio (1, 8000 * 30);
        const int beat = 2000 + 1000 * (int) song->tracks.size();
        for (int i = 0; i < audio.getNumSamples(); ++i)
            audio.setSample (0, i, (random.nextFloat() - 0.5f) * 1.6f * std::exp (-3.0f * (float) (i % beat) / (float) beat));
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        if (stream != nullptr)
            if (auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions()
                                  .withSampleRate (8000.0).withNumChannels (1).withBitsPerSample (16)))
                writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
        info->file = file.getFullPathName();
        song->tracks.push_back (std::move (info));
    }
    engine.concert->songs.push_back (std::move (song));
    vsView->select (0);
    setVsMode (true);
}

void MainComponent::clickMenu()
{
    juce::PopupMenu menu;
    auto store = [this] (const char* key, double value)
    {
        if (settings != nullptr) settings->setValue (key, value);
    };
    menu.addSectionHeader (U ("Saída do metrônomo"));
    juce::Component::SafePointer<MainComponent> safe (this);
    auto outputs = outputMenu (engine.clickOutput, outputCount(), [safe] (int r)
    {
        if (safe == nullptr) return;
        safe->engine.clickOutput = r;
        if (safe->settings != nullptr) safe->settings->setValue ("clickOutput", r);
    });
    menu.addSubMenu (route::name (engine.clickOutput), outputs);
    juce::PopupMenu volume;
    for (int db : { 6, 3, 0, -3, -6, -12, -18, -24 })
        volume.addItem (juce::String (db) + " dB", true, juce::roundToInt (engine.clickDb.load()) == db, [this, store, db]
        {
            engine.clickDb = (float) db;
            store ("clickDb", db);
        });
    menu.addSubMenu ("Volume", volume);
    menu.addSeparator();
    menu.addItem (U ("Para outras saídas, ative-as em “Áudio e MIDI”"), false, false, [] {});
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (clickButton));
}

void MainComponent::tap()
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (! taps.isEmpty() && now - taps.getLast() > 2000.0) taps.clear();
    taps.add (now);
    if (taps.size() > 5) taps.remove (0);
    if (taps.size() > 1)
        bpmSlider.setValue (60000.0 * (taps.size() - 1) / (taps.getLast() - taps.getFirst()));
}

//==============================================================================
void MainComponent::toolsMenu()
{
    juce::PopupMenu menu;
    menu.addItem ("Buscar plug-ins", [this] { scanPlugins(); });
    menu.addSeparator();
    menu.addItem ("Afinador", [this] { showTuner(); });
    menu.addSeparator();
    menu.addItem (U ("Escolher base de playback deste patch…"), [this] { chooseTrack(); });
    auto* patch = engine.activePatch();
    menu.addItem ("Remover base deste patch", patch != nullptr && patch->track.isNotEmpty(), false, [this]
    {
        if (auto* p = engine.activePatch()) p->track.clear();
        syncTrack (false);
    });
    menu.addSeparator();
    menu.addItem (engine.isRecording() ? U ("Parar gravação") : U ("Gravar a saída em WAV"), [this] { toggleRecording(); });
    menu.addSubMenu (U ("MIDI: afinador"), midiItems ("tuner"));
    menu.addSubMenu (U ("MIDI: gravar/parar"), midiItems ("record"));
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (toolsButton));
}

void MainComponent::showStripPanel (Strip& strip, juce::Component& anchorComp)
{
    showPanel (std::make_unique<StripPanel> (strip, *engine.concert), anchorComp);
}

// O painel fica dentro da janela e é fechado antes de qualquer canal ou patch ser destruído.
void MainComponent::showPanel (std::unique_ptr<juce::Component> content, juce::Component& anchorComp)
{
    closePanel();
    panelBox = &juce::CallOutBox::launchAsynchronously (std::move (content),
                                                        getLocalArea (&anchorComp, anchorComp.getLocalBounds()), this);
}

void MainComponent::closePanel()
{
    if (panelBox != nullptr)
    {
        panelBox->setVisible (false);
        panelBox->dismiss();
        panelBox = nullptr;
    }
}

void MainComponent::showPatchSettings()
{
    auto* patch = engine.activePatch();
    if (patch == nullptr) return;
    juce::Component::SafePointer<MainComponent> safe (this);
    auto panel = std::make_unique<PatchPanel> (*patch, [safe]
    {
        if (safe == nullptr) return;
        safe->syncTrack (false);
        safe->patchList.repaint();
        safe->repaint();
    });
    showPanel (std::move (panel), settingsButton);
}

void MainComponent::showTool (std::unique_ptr<juce::DocumentWindow>& window, const juce::String& title,
                              juce::Component* content)
{
    juce::Component::SafePointer<MainComponent> safe (this);
    auto* slot = &window;
    window = std::make_unique<ToolWindow> (title, content, [safe, slot] { if (safe != nullptr) slot->reset(); });
}

void MainComponent::showTuner()
{
    tunerWindow.reset();
    int inputs = 2;
    if (auto* device = devices.getCurrentAudioDevice())
        inputs = device->getActiveInputChannels().countNumberOfSetBits();
    showTool (tunerWindow, "Afinador", new TunerPanel (engine, inputs));
}

void MainComponent::toggleRecording()
{
    if (engine.isRecording())
    {
        engine.stopRecording();
        setStatus (U ("Gravação salva em Documentos › Classic Live"));
        return;
    }
    const auto target = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                            .getChildFile ("Classic Live")
                            .getChildFile (U ("Gravação ") + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H-%M-%S") + ".wav")
                            .getNonexistentSibling();
    setStatus (engine.startRecording (target) ? U ("Gravando: ") + target.getFileName()
                                              : U ("Não foi possível gravar em ") + target.getFullPathName());
}

void MainComponent::togglePlayback()
{
    if (engine.transport.isPlaying()) { engine.transport.stop(); return; }
    auto* patch = engine.activePatch();
    if (patch == nullptr || patch->track.isEmpty()) { chooseTrack(); return; }
    syncTrack (false);
    engine.transport.setPosition (0.0);
    engine.transport.start();
}

void MainComponent::chooseTrack()
{
    chooser = std::make_unique<juce::FileChooser> ("Base de playback",
        juce::File::getSpecialLocation (juce::File::userMusicDirectory), "*.wav;*.aif;*.aiff;*.mp3;*.flac;*.m4a;*.ogg");
    auto* patch = engine.activePatch();
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this, patch] (const juce::FileChooser& c)
    {
        if (! c.getResult().existsAsFile() || patch != engine.activePatch() || patch == nullptr) return;
        patch->track = c.getResult().getFullPathName();
        syncTrack (false);
    });
}

void MainComponent::syncTrack (bool patchChanged)
{
    auto* patch = engine.activePatch();
    if (patch == nullptr) return;
    const bool sameFile = patch->track.isNotEmpty() && engine.trackFile() == juce::File (patch->track);
    const juce::File wanted = patch->track.isEmpty() ? juce::File() : juce::File (patch->track);
    engine.trackDb = patch->trackDb.load();
    if (wanted != juce::File() && ! wanted.existsAsFile())
    {
        engine.loadTrack ({}, false);
        setStatus (U ("Base não encontrada: ") + wanted.getFileName());
        return;
    }
    if (! engine.loadTrack (wanted, patch->trackLoop))
        setStatus (U ("Formato de áudio não suportado: ") + wanted.getFileName());
    else if (patchChanged && patch->trackAuto && ! sameFile && wanted != juce::File())
        engine.transport.start();
}

void MainComponent::addAux()
{
    auto& aux = *engine.concert->aux;
    if ((int) aux.strips.size() >= numAux) { setStatus (U ("Máximo de 4 auxiliares.")); return; }
    auto strip = std::make_unique<Strip>();
    strip->isAux = true;
    strip->name = "Aux " + auxName ((int) aux.strips.size());
    modify ([this, &aux, &strip] { engine.addStrip (aux, std::move (strip)); });
}

//==============================================================================
void MainComponent::install (std::unique_ptr<Concert> concert, int index, double bpm)
{
    closePanel();
    clearMixer();
    closeEditors();
    engine.setConcert (std::move (concert));
    engine.prepare (engine.sampleRate(), engine.blockSize());
    engine.bpm = bpm;
    bpmSlider.setValue (bpm, juce::dontSendNotification);
    masterSlider.setValue (engine.concert->masterDb, juce::dontSendNotification);

    auto all = engine.concert->allPatches();
    if (! all.empty())
        engine.activate (all[(size_t) juce::jlimit (0, (int) all.size() - 1, index)]);
    engine.transport.stop();
    syncTrack (false);
    refresh();
    if (vsView != nullptr)
    {
        if (! engine.concert->songs.empty()) vsView->select (0);
        else vsView->refresh();
    }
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
    engine.activate (patch);
    syncTrack (true);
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

    auto& aux = *engine.concert->aux;
    for (int i = 0; i < (int) aux.strips.size(); ++i)
        strips.add (new StripView (*this, aux, i, false));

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
    closePanel();
    clearMixer();
    change();
    refresh();
}

void MainComponent::closeEditors()
{
    for (auto* patch : engine.concert->everyPatch())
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
    if (patch->colour != 0)
    {
        g.setColour (juce::Colour (patch->colour));
        g.fillRect (0, 2, 5, h - 4);
    }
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
    closePanel();
    juce::PopupMenu menu;
    Set* s = &set;
    for (auto [label, target] : { std::pair<const char*, const char*> { "MIDI: próximo patch", "next" },
                                  { "MIDI: patch anterior", "prev" }, { "MIDI: próximo set", "nextSet" },
                                  { "MIDI: set anterior", "prevSet" } })
        menu.addSubMenu (U (label), midiItems (target));
    menu.addSeparator();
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
        toolsButton.setButtonText (U ("Ferramentas ▾"));
        scanner.reset();   // interrompe a busca geral; o que já foi achado está gravado
        setStatus (U ("Busca interrompida. Use Ferramentas › Buscar plug-ins para continuar."));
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
            for (auto* patch : safe->engine.concert->everyPatch())
                for (auto& strip : patch->strips)
                    if (strip.get() == target)
                    {
                        safe->modify ([&]
                        {
                            if (replace && index < (int) target->slots.size())
                            {
                                safe->engine.removeSlot (*target, index);
                            }
                            if (index == 0 && ! target->isAudio && ! target->isAux && target->name.startsWith ("Canal "))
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
    const bool instrument = ! strip.isAudio && ! strip.isAux && slotIndex == 0;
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
        modify ([this, s, slotIndex] { engine.removeSlot (*s, slotIndex); });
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
    juce::Component::SafePointer<MainComponent> safeThis (this);
    menu.addSubMenu (U ("Saída: ") + route::name (strip.output), outputMenu (strip.output, outputCount(), [safeThis, s] (int r)
    {
        if (safeThis == nullptr) return;
        s->output = r;
        safeThis->rebuildMixer();
    }));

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

    if (strip.isAux)
    {
        menu.addItem ("Excluir auxiliar", [this, p, stripIndex]
        {
            modify ([this, p, stripIndex] { engine.removeStrip (*p, stripIndex); });
        });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchorComp));
        return;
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
void MainComponent::learn (const juce::String& target)
{
    learnTarget = target;
    engine.learning = true;
    setStatus (U ("Mova no seu controlador o botão para: ") + targetName (target));
}

juce::PopupMenu MainComponent::midiItems (const juce::String& target)
{
    juce::PopupMenu menu;
    auto& maps = engine.concert->mappings;
    juce::String current;
    bool inverted = false;
    for (auto& m : maps)
        if (m.target == target) { current = "CC " + juce::String (m.cc); inverted = m.low > m.high; }

    menu.addSectionHeader (targetName (target) + (current.isEmpty() ? juce::String() : "  [" + current + "]"));
    menu.addItem (U ("Aprender MIDI CC"), [this, target] { learn (target); });
    if (engine.learning)
        menu.addItem (U ("Cancelar aprendizado"), [this] { engine.learning = false; setStatus ({}); });

    const bool continuous = target == "master" || target.contains ("vol") || target.contains ("pan") || target.startsWith ("aux");
    if (continuous)
        menu.addItem ("Inverter o curso", current.isNotEmpty(), inverted, [this, target]
        {
            for (auto& m : engine.concert->mappings)
                if (m.target == target) std::swap (m.low, m.high);
        });
    menu.addItem (U ("Remover ") + (current.isEmpty() ? juce::String ("CC") : current), current.isNotEmpty(), false, [this, target]
    {
        auto& all = engine.concert->mappings;
        for (auto it = all.begin(); it != all.end();)
            it = it->target == target ? all.erase (it) : std::next (it);
        engine.setMappedControllers (all);
    });
    menu.addSeparator();
    menu.addItem (U ("Apagar todos os MIDI CC do concerto"), ! maps.empty(), false, [this]
    {
        engine.concert->mappings.clear();
        engine.setMappedControllers ({});
    });
    return menu;
}

void MainComponent::showMidiMenu (juce::Component& control, const juce::String& target)
{
    midiItems (target).showMenuAsync (juce::PopupMenu::Options().withTargetComponent (control));
}

void MainComponent::applyController (int cc, int value)
{
    if (loading) return;
    auto& maps = engine.concert->mappings;
    if (engine.learning)
    {
        // a ação passa a ter só este controle; o controle pode ter várias ações
        for (auto it = maps.begin(); it != maps.end();)
            it = it->target == learnTarget ? maps.erase (it) : std::next (it);
        maps.push_back ({ cc, learnTarget, 0.0f, 1.0f });
        engine.learning = false;
        engine.setMappedControllers (maps);
        lastController[(size_t) cc] = value;
        setStatus (targetName (learnTarget) + " agora responde ao CC " + juce::String (cc));
        return;
    }

    const bool rising = value >= 64 && lastController[(size_t) cc] < 64;
    lastController[(size_t) cc] = value;

    const auto actions = maps;   // uma ação pode trocar de patch no meio da lista
    for (auto& m : actions)
    {
        if (m.cc != cc) continue;
        const auto& t = m.target;
        const float amount = m.low + (m.high - m.low) * (float) value / 127.0f;
        const float db = juce::jmap (std::sqrt (juce::jlimit (0.0f, 1.0f, amount)), -60.0f, 6.0f);
        const int i = t.retainCharacters ("0123456789").getIntValue();

        if (t.startsWith ("vs"))   // faixas e transporte do modo VS
        {
            if (t == "vsstop") { if (rising) { engine.multitrack.stop(); engine.multitrack.seek (0); } continue; }
            auto* song = engine.multitrack.song();
            if (song == nullptr || i >= (int) song->tracks.size()) continue;
            auto& track = *song->tracks[(size_t) i];
            if (t.startsWith ("vsvol"))                  track.gainDb = db;
            else if (t.startsWith ("vsmute") && rising)  track.mute = ! track.mute;
            else if (t.startsWith ("vssolo") && rising)  track.solo = ! track.solo;
            continue;
        }

        // canais: do patch ativo, "g" = do concerto, "x" = auxiliares ("auxN" é o volume do auxiliar)
        const bool isAux = t.startsWith ("aux") || t.startsWith ("x");
        auto* patch = t.startsWith ("g") ? engine.concert->global.get()
                    : isAux ? engine.concert->aux.get() : engine.activePatch();
        Strip* strip = patch != nullptr && i < (int) patch->strips.size() ? patch->strips[(size_t) i].get() : nullptr;
        const auto what = t.startsWith ("g") || t.startsWith ("x") ? t.substring (1) : t;

        if (what.startsWith ("vol") || what.startsWith ("aux")) { if (strip != nullptr) strip->gainDb = db; }
        else if (what.startsWith ("pan") && t != "panic")  { if (strip != nullptr) strip->pan = amount * 2.0f - 1.0f; }
        else if (what.startsWith ("mute")) { if (strip != nullptr && rising) { strip->mute = ! strip->mute; rebuildMixer(); } }
        else if (what.startsWith ("solo")) { if (strip != nullptr && rising) { strip->solo = ! strip->solo; rebuildMixer(); } }
        else if (t == "master") { engine.concert->masterDb = db; masterSlider.setValue (db, juce::dontSendNotification); }
        else if (! rising) continue;
        else if (t == "next") step (1);
        else if (t == "prev") step (-1);
        else if (t == "nextSet") stepSet (1);
        else if (t == "prevSet") stepSet (-1);
        else if (t == "panic") engine.panic();
        else if (t == "play") { if (vsMode) vsView->toggle(); else togglePlayback(); }
        else if (t == "record") toggleRecording();
        else if (t == "tap") tap();
        else if (t == "metronome") { engine.metronome = ! engine.metronome; metronomeButton.setToggleState (engine.metronome, juce::dontSendNotification); }
        else if (t == "tuner") { if (tunerWindow != nullptr) tunerWindow.reset(); else showTuner(); }
    }
}

void MainComponent::stepSet (int delta)
{
    auto& sets = engine.concert->sets;
    for (int s = 0; s < (int) sets.size(); ++s)
        if (sets[(size_t) s].get() == setOf (engine.activePatch()))
        {
            const int target = s + delta;
            if (juce::isPositiveAndBelow (target, (int) sets.size()) && ! sets[(size_t) target]->patches.empty())
                selectPatch (sets[(size_t) target]->patches.front().get());
            return;
        }
}

void MainComponent::programChange (int program)
{
    if (loading) return;
    auto all = engine.concert->allPatches();
    const int bank = engine.bankMsb * 128 + engine.bankLsb;
    bool anyExplicit = false;
    for (auto* patch : all)
    {
        anyExplicit = anyExplicit || patch->program >= 0;
        if (patch->program == program && (patch->bank < 0 || patch->bank == bank))
        {
            selectPatch (patch);
            return;
        }
    }
    if (! anyExplicit) selectIndex (program);
}

//==============================================================================
void MainComponent::fileMenu()
{
    juce::PopupMenu menu;
    menu.addItem ("Novo concerto", [this] { confirmDiscard ([this] { newConcert(); }); });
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
            safe->toolsButton.setButtonText ("Buscando " + name.upToFirstOccurrenceOf (" ", false, false));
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
            safe->toolsButton.setButtonText (U ("Ferramentas ▾"));
            if (safe->settings != nullptr) safe->settings->setValue ("scanComplete", true);
        });
    };
    setStatus (U ("Procurando plug-ins… você pode continuar usando o app."));
    scanner->startThread();
}

void MainComponent::showAudioSettings()
{
    auto* selector = new juce::AudioDeviceSelectorComponent (devices, 0, 32, 2, maxOutputs, true, false, false, false);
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
bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    if (loading) return true;
    const int code = key.getKeyCode();
    if (vsMode && ! key.getModifiers().isCommandDown())
    {
        if (code == juce::KeyPress::spaceKey) { vsView->toggle(); return true; }
        return false;
    }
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

    playButton.setButtonText (engine.transport.isPlaying() ? U ("■ Parar base") : U ("▶ Base"));
    if (engine.isRecording() && status.isEmpty()) setStatus ("Gravando");

    for (auto* strip : strips) strip->tick();
    repaint (meterArea);
    repaint (statusArea);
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
    auto* shown = engine.activePatch();
    g.setColour (shown != nullptr && shown->colour != 0 ? juce::Colour (shown->colour) : colours::line);
    g.drawRoundedRectangle (d.toFloat(), 9.0f, shown != nullptr && shown->colour != 0 ? 2.5f : 1.0f);
    if (shown != nullptr)
    {
        g.setColour (colours::dim);
        g.setFont (font (12.0f));
        auto info = juce::Rectangle<int> (d.getRight() - 256, d.getY() + 42, 240, 42);
        g.drawFittedText (shown->notes, info, juce::Justification::topRight, 2, 1.0f);
    }
    auto header = d.reduced (16, 8);
    header.removeFromRight (250);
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
    if (engine.isRecording()) right = U ("● GRAVANDO  ·  ") + right;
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
    place (stageButton, 62, 0);
    place (vsButton, 48, 12);
    place (toolsButton, 132);
    place (audioButton, 104);
    panicButton.setBounds (top.removeFromRight (84));
    top.removeFromRight (8);
    keyboardButton.setBounds (top.removeFromRight (74));
    top.removeFromRight (8);
    clickButton.setBounds (top.removeFromRight (24));
    top.removeFromRight (2);
    metronomeButton.setBounds (top.removeFromRight (90));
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
    meterArea = m.removeFromRight (14).withTrimmedBottom (20);
    masterSlider.setBounds (m);

    settingsButton.setBounds (displayArea.getRight() - 146, displayArea.getY() + 10, 134, 26);
    playButton.setBounds (displayArea.getRight() - 252, displayArea.getY() + 10, 100, 26);

    auto addRow = area.removeFromBottom (28);
    addInstrumentButton.setBounds (addRow.removeFromLeft (130));
    addRow.removeFromLeft (6);
    addAudioButton.setBounds (addRow.removeFromLeft (160));
    addRow.removeFromLeft (6);
    addAuxButton.setBounds (addRow.removeFromLeft (110));
    area.removeFromBottom (6);
    mixerView.setBounds (area);

    if (vsView != nullptr)
        vsView->setBounds (getLocalBounds().withTrimmedTop (topHeight + 1).withTrimmedBottom (24));
    rebuildMixer();
}
} // namespace cl
