#include "Views.h"
#include "SongBar.h"
#include "EqPanel.h"
#include "Panels.h"
#include "Tracks.h"
#include "VSView.h"

namespace cl
{
namespace
{
constexpr int topHeight = 56, sidebarWidth = 250, displayHeight = 92, masterWidth = 168;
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

    button (menuButton, U ("☰"), [this] { mainMenu(); });
    menuButton.setTooltip (U ("Concerto, ferramentas e áudio"));
    button (stageButton, "Palco", [this] { setMode (0); });
    button (vsButton, "Mixer", [this] { setMode (1); });
    stageButton.setToggleState (true, juce::dontSendNotification);
    button (clickButton, U ("▾"), [this] { clickMenu(); });
    clickButton.setTooltip (U ("Saída e volume do metrônomo"));
    button (settingsButton, "Ajustes do patch", [this] { showPatchSettings(); });
    button (playButton, U ("▶ Base"), [this] { togglePlayback(); });
    button (addAuxButton, "+ Auxiliar", [this] { addAux(); });
    button (metronomeButton, U ("Metrônomo"), [this] { engine.metronome = metronomeButton.getToggleState(); });
    metronomeButton.setClickingTogglesState (true);
    button (tapButton, "Tap", [this] { tap(); });
    button (panicButton, U ("PÂNICO"), [this] { engine.panic(); keyboardState.reset(); });
    panicButton.setColour (juce::TextButton::buttonColourId, colours::red.darker (0.5f));

    button (playInButton, U ("C ▾"), [this] { keyMenu (true); });
    button (hearInButton, U ("C ▾"), [this] { keyMenu (false); });
    playInButton.setTooltip (U ("Tom em que você toca"));
    hearInButton.setTooltip (U ("Tom que o público ouve: o patch é transposto da diferença"));
    button (beatsButton, "4/4", [this] { beatsMenu(); });
    beatsButton.setTooltip (U ("Tempos por compasso"));
    button (lockButton, "Travar patch", [this] { engine.patchLock = lockButton.getToggleState(); });
    lockButton.setClickingTogglesState (true);
    lockButton.setColour (juce::TextButton::buttonOnColourId, colours::amber.darker (0.35f));
    lockButton.setTooltip (U ("Ignora trocas de patch (lista, Prev/Next e MIDI) até destravar"));
    lockButton.target = "lock";
    button (setButton, U ("Set ▾"), [this] { setMenu(); });
    button (prevButton, "Prev", [this] { step (-1); });
    button (nextButton, "Next", [this] { step (1); });
    button (plusButton, "+", [this] { plusMenu(); });
    plusButton.setTooltip (U ("Novo patch ou set, mover patch"));
    button (saveSnapshotButton, U ("+ Snapshot"), [this]
    {
        auto* p = engine.activePatch();
        if (p == nullptr) return;
        ask (U ("Novo snapshot"), "Snapshot " + juce::String ((int) p->snapshots.size() + 1),
             [this] (juce::String n) { captureSnapshot (n); });
    });
    saveSnapshotButton.setTooltip (U ("Guarda volume, pan, mute, solo e efeitos ligados de todos os canais deste patch"));
    button (addInstrumentButton, "+ Instrumento", [this] { if (auto* p = editTarget()) addChannel (*p, false); });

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

    masterSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    masterSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 20);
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

    keyboardState.addListener (this);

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
            audioStarted = true;
            audioAliveAt = juce::Time::getMillisecondCounter();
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
    vsView->onEq = [this] (Eq& eq, const juce::String& name) { showEq (eq, name); };
    vsView->onRemoving = [this] { eqWindow.reset(); };
    masterEqButton.setTooltip (U ("Equalizador da saída principal"));
    masterEqButton.setWantsKeyboardFocus (false);
    masterEqButton.onClick = [this] { showEq (engine.concert->masterEq, U ("Saída geral")); };
    addAndMakeVisible (masterEqButton);
    vsView->onRollMenu = [this] (juce::Component& anchor) { rollMenu (anchor); };
    addChildComponent (*vsView);
    songBar = std::make_unique<SongBar> (engine);
    songBar->onSelect = [this] (int i) { vsView->select (i); rebuildMixer(); };
    songBar->onPlay = [this] { vsView->toggle(); };
    songBar->onMixer = [this] { setMode (1); };
    songBar->onTracks = [this] { rebuildMixer(); };
    songBar->onSequencer = [this] (juce::Component& anchor) { rollMenu (anchor); };
    addAndMakeVisible (*songBar);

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

void MainComponent::setVsMode (bool on) { setMode (on ? 1 : 0); }

Patch* MainComponent::editTarget() const
{
    return engine.activePatch();
}

void MainComponent::setMode (int mode)
{
    closePanel();
    vsMode = mode == 1;
    stageButton.setToggleState (mode == 0, juce::dontSendNotification);
    vsButton.setToggleState (mode == 1, juce::dontSendNotification);
    vsView->setVisible (vsMode);
    songBar->setVisible (! vsMode);
    const bool stage = mode == 0;
    for (juce::Component* c : { (juce::Component*) &saveSnapshotButton, (juce::Component*) &patchList, (juce::Component*) &setButton,
                                (juce::Component*) &prevButton, (juce::Component*) &nextButton, (juce::Component*) &plusButton,
                                (juce::Component*) &settingsButton, (juce::Component*) &playButton })
        c->setVisible (stage);
    for (auto* b : snapshotButtons) b->setVisible (stage);
    for (auto* b : sceneButtons) b->setVisible (stage);
    if (sceneAddButton != nullptr) sceneAddButton->setVisible (stage);
    if (sceneStopButton != nullptr) sceneStopButton->setVisible (stage);
    if (vsMode) { vsView->refresh(); vsView->toFront (false); }
    resized();
    grabKeyboardFocus();
}

// Concerto de exemplo, só para as capturas de tela: canais vazios, sem plug-ins.
void MainComponent::newDemoConcert()
{
    auto concert = std::make_unique<Concert>();
    concert->name = U ("Culto de domingo");
    auto set = std::make_unique<Set>();
    set->name = U ("Domingo de manhã");
    for (const char* name : { "Glorious Day", "House of the Lord", "King of Kings", "Beautiful Day", "This Is Amazing Grace" })
    {
        auto patch = std::make_unique<Patch>();
        patch->name = name;
        set->patches.push_back (std::move (patch));
    }
    auto& patch = *set->patches[1];
    patch.playIn = 0;
    patch.hearIn = 2;
    struct Channel { const char* name; int low, high; float db; };
    const Channel channels[] { { "SK Grand | Hall", 36, 108, 0.0f }, { "Altar Call Pad", 48, 96, -3.0f },
                               { "Regal String Pad", 48, 84, -6.0f }, { "Trance Lead", 72, 108, -4.0f },
                               { "Synth Bass", 21, 55, -2.0f } };
    for (auto& c : channels)
    {
        auto strip = std::make_unique<Strip>();
        strip->name = c.name;
        strip->keyLow = c.low;
        strip->keyHigh = c.high;
        strip->gainDb = c.db;
        patch.strips.push_back (std::move (strip));
    }
    for (const char* name : { "Verse", "Chorus", "Verse 2", "Big Chorus", "Bridge" })
    {
        Snapshot snap;
        snap.name = name;
        for (auto& strip : patch.strips) snap.channels.push_back ({ strip->gainDb, 0.0f, false, false, {} });
        patch.snapshots.push_back (std::move (snap));
    }
    patch.snapshot = 0;
    concert->sets.push_back (std::move (set));
    install (std::move (concert), 1, 142.0);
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
    song->markers = { { 0.0, U ("Intro") }, { 4.0, U ("Verso 1") }, { 12.0, U ("Refrão") },
                      { 19.0, U ("Verso 2") }, { 25.0, U ("Final") } };
    engine.concert->songs.push_back (std::move (song));
    vsView->select (0);
    engine.multitrack.seek (6.0);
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
juce::PopupMenu MainComponent::toolsItems()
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
    return menu;
}

void MainComponent::showDrumMap (Strip& strip, juce::Component& anchorComp)
{
    showPanel (std::make_unique<DrumMapPanel> (engine, strip), anchorComp);
}

// Lista os canais de instrumento (do patch ativo e do concerto) para abrir o piano roll, também no modo VS.
void MainComponent::rollMenu (juce::Component& anchorComp)
{
    juce::PopupMenu menu;
    juce::Component::SafePointer<MainComponent> safe (this);
    int count = 0;
    auto add = [&] (Patch* patch, const juce::String& prefix)
    {
        if (patch == nullptr) return;
        for (auto& strip : patch->strips)
            if (! strip->isAudio && ! strip->isAux)
            {
                Strip* raw = strip.get();
                menu.addItem (prefix + raw->name + (raw->seq.running.load() ? U ("  (tocando)") : juce::String()),
                              [safe, raw] { if (safe != nullptr) safe->showRoll (*raw); });
                ++count;
            }
    };
    add (engine.activePatch(), {});
    add (engine.concert->global.get(), U ("Concerto: "));
    menu.addSeparator();
    menu.addItem (U ("Todas as trilhas…"), [safe] { if (safe != nullptr) safe->showTracks(); });
    if (count == 0) menu.addItem (U ("Crie um canal de instrumento no Palco"), false, false, [] {});
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchorComp));
}

void MainComponent::showTracks()
{
    auto* panel = new TracksPanel (engine);
    panel->onEdit = [this] (Strip& s) { showRoll (s); };
    panel->onMidiMenu = [this] (juce::Component& c, const juce::String& target) { showMidiMenu (c, target); };
    tracksWindow.reset();
    showTool (tracksWindow, U ("Trilhas do sequenciador"), panel);
}

// Alvos "seq…": o número é a posição do canal; "g" = canal do concerto.
void MainComponent::sequencerControl (const juce::String& target)
{
    if (target == "seqall") { seqToggleAll (engine); return; }
    auto* patch = target.startsWith ("g") ? engine.concert->global.get() : engine.activePatch();
    const int index = target.retainCharacters ("0123456789").getIntValue();
    if (patch == nullptr || index >= (int) patch->strips.size()) return;
    auto& strip = *patch->strips[(size_t) index];
    if (strip.isAudio || strip.isAux) return;
    if (target.contains ("play"))       seqToggle (strip);
    else if (target.contains ("rec"))   seqRecord (engine, strip, ! strip.seq.recording.load());
    else if (target.contains ("mute"))  strip.seq.muted = ! strip.seq.muted.load();
    else if (target.contains ("solo"))  strip.seq.solo = ! strip.seq.solo.load();
    else if (target.contains ("clear")) seqClear (strip);
}

void MainComponent::showEq (Eq& eq, const juce::String& name)
{
    eqWindow.reset();
    showTool (eqWindow, "EQ: " + name, new EqPanel (eq, name));
}

void MainComponent::showRoll (Strip& strip)
{
    rollWindow.reset();
    showTool (rollWindow, U ("Sequenciador: ") + strip.name, new DrumRollPanel (engine, strip));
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
    rollWindow.reset();
    tracksWindow.reset();
    eqWindow.reset();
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
    engine.bpm = bpm;                    // o andamento do concerto vale mais que o do estilo
    bpmSlider.setValue (bpm, juce::dontSendNotification);
    setMode (0);

    auto all = engine.concert->allPatches();
    if (! all.empty())
        engine.activate (all[(size_t) juce::jlimit (0, (int) all.size() - 1, index)]);
    for (auto* patch : engine.concert->everyPatch())        // abrir um concerto não dispara as sequências
        for (auto& strip : patch->strips)
            strip->seq.running = false;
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
    if (engine.patchLock && engine.activePatch() != nullptr)
    {
        setStatus (U ("Patch travado: destrave para trocar."));
        refresh();   // a lista volta a mostrar o patch ativo
        return;
    }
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
    rebuildSnapshots();
    rebuildMixer();
    updateTopControls();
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
    songStrips.clear();
}

void MainComponent::rebuildMixer()
{
    const auto scroll = mixerView.getViewPosition();
    strips.clear();
    songStrips.clear();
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
    auto* song = engine.multitrack.song();
    shownSong = song;
    shownSongTracks = song != nullptr ? (int) song->tracks.size() : 0;
    if (song != nullptr && ! vsMode && songBar != nullptr && songBar->showTracks())
        for (int i = 0; i < (int) song->tracks.size(); ++i)
            songStrips.add (new SongStrip (*this, *song->tracks[(size_t) i], i));
    const int gap = songStrips.isEmpty() ? 0 : 10;
    mixer.setSize (juce::jmax (1, (strips.size() + songStrips.size()) * StripView::width + gap), height);
    for (int i = 0; i < songStrips.size(); ++i)
    {
        mixer.addAndMakeVisible (songStrips[i]);
        songStrips[i]->setBounds ((strips.size() + i) * StripView::width + gap, 0, StripView::width, height);
    }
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
    rollWindow.reset();
    tracksWindow.reset();
    eqWindow.reset();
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
    menu.addItem (strip.isAux ? U ("Excluir auxiliar") : U ("Excluir canal"), [this, p, stripIndex]
    {
        modify ([this, p, stripIndex] { engine.removeStrip (*p, stripIndex); });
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

    menu.addSeparator();

    juce::PopupMenu tints;
    tints.addItem (U ("Automática"), true, strip.colour == 0, [s] { s->colour = 0; });
    for (int c = 0; c < numChannelColours; ++c)
    {
        const auto value = channelPalette[c];
        juce::PopupMenu::Item item (U ("Cor ") + juce::String (c + 1));
        item.setColour (juce::Colour (value)).setTicked (strip.colour == value).setAction ([s, value] { s->colour = value; });
        tints.addItem (item);
    }
    menu.addSubMenu (U ("Cor do canal"), tints);

    if (! strip.isAux && ! strip.isAudio)
    {
        menu.addItem (strip.arpSettings.on ? U ("Arpejador… (ligado)") : U ("Arpejador…"),
                      [this, s, anchorComp = &anchorComp] { showPanel (std::make_unique<ArpPanel> (*s), *anchorComp); });
        menu.addItem (U ("Sequenciador…"), [this, s] { showRoll (*s); });
        menu.addItem (U ("Trilhas do sequenciador…"), [this] { showTracks(); });
        menu.addItem (U ("Mapa da bateria…"), [this, s, anchorComp = &anchorComp] { showDrumMap (*s, *anchorComp); });
    }

    if (strip.isAux)
    {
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

        if (t.startsWith ("scene")) { if (rising) sceneControl (t); continue; }
        if (t.contains ("seq")) { if (rising) sequencerControl (t); continue; }
        if (t.startsWith ("snap")) { if (rising) recallSnapshot (i); continue; }
        if (t == "lock") { if (rising) { engine.patchLock = ! engine.patchLock; updateTopControls(); } continue; }

        if (t.startsWith ("vs"))   // faixas e transporte do modo VS
        {
            if (t == "vsplay") { if (rising) vsView->toggle(); continue; }
            if (t == "vsstop") { if (rising) { engine.multitrack.stop(); engine.multitrack.seek (0); } continue; }
            if (t == "vsnext" || t == "vsprev") { if (rising) vsView->jumpMarker (t == "vsnext" ? 1 : -1); continue; }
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
        auto* patch = t.startsWith ("g") ? engine.concert->global.get() : isAux ? engine.concert->aux.get() : engine.activePatch();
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
juce::PopupMenu MainComponent::fileItems()
{
    juce::PopupMenu menu;
    menu.addItem ("Novo concerto", [this] { confirmDiscard ([this] { newConcert(); }); });
    menu.addItem (U ("Abrir…"), [this] { confirmDiscard ([this] { openDialog(); }); });
    menu.addSeparator();
    menu.addItem ("Salvar", [this] { save (false); });
    menu.addItem (U ("Salvar como…"), [this] { save (true); });
    return menu;
}

void MainComponent::mainMenu()
{
    juce::PopupMenu menu;
    menu.addSubMenu ("Concerto", fileItems());
    menu.addSubMenu ("Ferramentas", toolsItems());
    menu.addItem (U ("Trilhas do sequenciador…"), [this] { showTracks(); });
    menu.addSeparator();
    menu.addItem (U ("Áudio e MIDI…"), [this] { showAudioSettings(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (menuButton));
}

static const char* const noteNames[] { "C", "D♭", "D", "E♭", "E", "F", "G♭", "G", "A♭", "A", "B♭", "B" };

void MainComponent::keyMenu (bool play)
{
    auto* patch = engine.activePatch();
    if (patch == nullptr) return;
    juce::PopupMenu menu;
    auto& target = play ? patch->playIn : patch->hearIn;
    menu.addSectionHeader (play ? U ("Tom em que você toca") : U ("Tom que o público ouve"));
    for (int n = 0; n < 12; ++n)
        menu.addItem (U (noteNames[n]), true, target == n, [this, &target, n] { target = n; updateTopControls(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (play ? playInButton : hearInButton));
}

void MainComponent::beatsMenu()
{
    juce::PopupMenu menu;
    for (int n = 2; n <= 12; ++n)
        menu.addItem (juce::String (n) + "/4", true, engine.beatsPerBar == n, [this, n]
        {
            engine.beatsPerBar = n;
            if (auto* p = engine.activePatch()) p->beats = n;
            updateTopControls();
        });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (beatsButton));
}

void MainComponent::setMenu()
{
    juce::PopupMenu menu;
    auto* current = setOf (engine.activePatch());
    for (auto& set : engine.concert->sets)
    {
        Set* raw = set.get();
        menu.addItem (raw->name, ! raw->patches.empty(), raw == current, [this, raw] { selectPatch (raw->patches.front().get()); });
    }
    menu.addSeparator();
    menu.addItem (U ("Novo set"), [this] { addSet(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (setButton));
}

void MainComponent::plusMenu()
{
    juce::PopupMenu menu;
    menu.addItem ("Novo patch", [this] { addPatch(); });
    menu.addItem ("Novo set", [this] { addSet(); });
    menu.addSeparator();
    menu.addItem (U ("Mover patch para cima"), [this] { movePatch (-1); });
    menu.addItem (U ("Mover patch para baixo"), [this] { movePatch (1); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (plusButton));
}

// Textos dos controles que dependem do patch ativo.
void MainComponent::updateTopControls()
{
    auto* patch = engine.activePatch();
    const auto play = U (noteNames[patch != nullptr ? patch->playIn.load() : 0]) + U (" ▾");
    const auto hear = U (noteNames[patch != nullptr ? patch->hearIn.load() : 0]) + U (" ▾");
    if (playInButton.getButtonText() != play) playInButton.setButtonText (play);
    if (hearInButton.getButtonText() != hear) hearInButton.setButtonText (hear);
    const auto bars = juce::String (engine.beatsPerBar.load()) + "/4";
    if (beatsButton.getButtonText() != bars) beatsButton.setButtonText (bars);
    const auto* set = setOf (patch);
    const auto name = (set != nullptr ? set->name : juce::String ("Set")) + U (" ▾");
    if (setButton.getButtonText() != name) setButton.setButtonText (name);
    if (lockButton.getToggleState() != engine.patchLock.load()) lockButton.setToggleState (engine.patchLock, juce::dontSendNotification);
}

//==============================================================================
// Snapshots: estados guardados dos canais do patch (Verse, Chorus, Bridge…).
void MainComponent::captureSnapshot (const juce::String& name)
{
    auto* patch = engine.activePatch();
    if (patch == nullptr) return;
    Snapshot snap;
    snap.name = name.isEmpty() ? juce::String ("Snapshot") : name;
    for (auto& strip : patch->strips)
    {
        Snapshot::Channel c;
        c.gainDb = strip->gainDb;
        c.pan = strip->pan;
        c.mute = strip->mute;
        c.solo = strip->solo;
        for (auto& slot : strip->slots) c.bypass.push_back (slot->bypass.load());
        snap.channels.push_back (std::move (c));
    }
    patch->snapshots.push_back (std::move (snap));
    patch->snapshot = (int) patch->snapshots.size() - 1;
    rebuildSnapshots();
}

void MainComponent::recallSnapshot (int index)
{
    auto* patch = engine.activePatch();
    if (patch == nullptr || ! juce::isPositiveAndBelow (index, (int) patch->snapshots.size())) return;
    const auto& snap = patch->snapshots[(size_t) index];
    for (size_t i = 0; i < patch->strips.size() && i < snap.channels.size(); ++i)
    {
        auto& strip = *patch->strips[i];
        const auto& c = snap.channels[i];
        strip.gainDb = c.gainDb;
        strip.pan = c.pan;
        strip.mute = c.mute;
        strip.solo = c.solo;
        for (size_t k = 0; k < strip.slots.size() && k < c.bypass.size(); ++k)
            strip.slots[k]->bypass = c.bypass[k];
    }
    patch->snapshot = index;
    for (int i = 0; i < snapshotButtons.size(); ++i)
        snapshotButtons[i]->setToggleState (i == index, juce::dontSendNotification);
    rebuildMixer();
}


void MainComponent::snapshotMenu (int index)
{
    auto* patch = engine.activePatch();
    if (patch == nullptr || ! juce::isPositiveAndBelow (index, (int) patch->snapshots.size())) return;
    juce::PopupMenu menu;
    menu.addItem ("Atualizar com o estado atual", [this, patch, index]
    {
        const auto name = patch->snapshots[(size_t) index].name;
        patch->snapshots.erase (patch->snapshots.begin() + index);
        captureSnapshot (name);
        auto moved = std::move (patch->snapshots.back());
        patch->snapshots.pop_back();
        patch->snapshots.insert (patch->snapshots.begin() + index, std::move (moved));
        patch->snapshot = index;
        rebuildSnapshots();
    });
    menu.addItem ("Renomear", [this, patch, index]
    {
        ask ("Renomear snapshot", patch->snapshots[(size_t) index].name, [this, patch, index] (juce::String n)
        {
            if (index < (int) patch->snapshots.size()) patch->snapshots[(size_t) index].name = n;
            rebuildSnapshots();
        });
    });
    menu.addItem ("Excluir", [this, patch, index]
    {
        patch->snapshots.erase (patch->snapshots.begin() + index);
        patch->snapshot = -1;
        rebuildSnapshots();
    });
    menu.addSeparator();
    menu.addSubMenu (U ("MIDI: chamar este snapshot"), midiItems ("snap" + juce::String (index)));
    menu.showMenuAsync (juce::PopupMenu::Options());
}

namespace
{
struct SnapshotButton : juce::TextButton
{
    std::function<void()> onContext;
    void mouseDown (const juce::MouseEvent& e) override
    {
        context = e.mods.isPopupMenu();
        if (context) { if (onContext) onContext(); }
        else juce::TextButton::mouseDown (e);
    }
    void mouseUp (const juce::MouseEvent& e) override   { if (! context) juce::TextButton::mouseUp (e); }
    void mouseDrag (const juce::MouseEvent& e) override { if (! context) juce::TextButton::mouseDrag (e); }
    bool context = false;
};
} // namespace

// Grade de cenas: um botão por cena do patch; todos os canais trocam juntos no próximo compasso.
void MainComponent::rebuildScenes()
{
    sceneButtons.clear();
    if (sceneAddButton == nullptr)
    {
        auto plus = std::make_unique<juce::TextButton> (U ("+ Cena"));
        plus->setTooltip (U ("Cria uma cena nova, copiando o que está na atual"));
        plus->onClick = [this] { sceneAdd (engine); rebuildScenes(); };
        auto stop = std::make_unique<SnapshotButton>();
        stop->setButtonText (U ("■ Parar"));
        auto* raw = stop.get();
        raw->onClick = [this] { sceneStopAll (engine); };
        raw->onContext = [this, raw] { showMidiMenu (*raw, "scenestop"); };
        sceneAddButton = std::move (plus);
        sceneStopButton = std::move (stop);
        addAndMakeVisible (*sceneAddButton);
        addAndMakeVisible (*sceneStopButton);
    }
    if (auto* patch = engine.activePatch())
        for (int i = 0; i < (int) patch->scenes.size(); ++i)
        {
            auto* b = new SnapshotButton();
            b->setButtonText (U ("▶ ") + patch->scenes[(size_t) i]);
            b->setTooltip (U ("Dispara a cena no próximo compasso. Botão direito: renomear, apagar ou MIDI CC."));
            b->onClick = [this, i] { sceneLaunch (engine, i); updateScenes(); };
            b->onContext = [this, i] { sceneMenu (i); };
            sceneButtons.add (b);
            addAndMakeVisible (b);
            b->setVisible (! vsMode);
        }
    sceneAddButton->setVisible (! vsMode);
    sceneStopButton->setVisible (! vsMode);
    sceneAddButton->setEnabled (engine.activePatch() != nullptr && (int) engine.activePatch()->scenes.size() < maxScenes);
    updateScenes();
    layoutSnapshots();
}

void MainComponent::updateScenes()
{
    auto* patch = engine.activePatch();
    if (patch == nullptr) return;
    bool running = false;
    int waiting = -1;
    for (auto* p : { patch, engine.concert->global.get() })
        for (auto& strip : p->strips)
        {
            running = running || strip->seq.running.load();
            if (strip->seq.running.load() && strip->seq.queued.load() >= 0) waiting = strip->seq.queued.load();
        }
    for (int i = 0; i < sceneButtons.size(); ++i)
    {
        const bool current = i == patch->scene;
        sceneButtons[i]->setColour (juce::TextButton::buttonColourId,
                                    i == waiting ? colours::amber.darker (0.4f)
                                    : current ? (running ? colours::green.darker (0.5f) : colours::accent) : colours::raised);
    }
}

void MainComponent::sceneControl (const juce::String& target)
{
    auto* patch = engine.activePatch();
    if (patch == nullptr) return;
    if (target == "scenestop") sceneStopAll (engine);
    else if (target == "scenenext") sceneLaunch (engine, (patch->scene + 1) % juce::jmax (1, (int) patch->scenes.size()));
    else sceneLaunch (engine, target.retainCharacters ("0123456789").getIntValue());
    updateScenes();
}

void MainComponent::sceneMenu (int index)
{
    auto* patch = engine.activePatch();
    if (patch == nullptr || ! juce::isPositiveAndBelow (index, (int) patch->scenes.size())) return;
    juce::PopupMenu menu;
    menu.addItem ("Renomear", [this, patch, index]
    {
        auto* box = new juce::AlertWindow ("Renomear cena", U ("Intro, Verso, Refrão…"), juce::MessageBoxIconType::NoIcon);
        box->addTextEditor ("name", patch->scenes[(size_t) index]);
        box->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        box->addButton ("Cancelar", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        box->enterModalState (true, juce::ModalCallbackFunction::create ([this, box, patch, index] (int result)
        {
            const auto name = box->getTextEditorContents ("name").trim();
            if (result == 1 && name.isNotEmpty() && patch == engine.activePatch() && index < (int) patch->scenes.size())
            {
                patch->scenes[(size_t) index] = name;
                rebuildScenes();
            }
        }), true);
    });
    menu.addItem (U ("Apagar cena"), patch->scenes.size() > 1, false, [this, index] { sceneRemove (engine, index); rebuildScenes(); });
    menu.addSubMenu (U ("MIDI CC desta cena"), midiItems ("scene" + juce::String (index)));
    menu.addSubMenu (U ("MIDI CC de \"próxima cena\""), midiItems ("scenenext"));
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (sceneButtons[index]));
}

void MainComponent::rebuildSnapshots()
{
    snapshotButtons.clear();
    if (auto* patch = engine.activePatch())
        for (int i = 0; i < (int) patch->snapshots.size(); ++i)
        {
            auto* b = new SnapshotButton();
            b->setButtonText (patch->snapshots[(size_t) i].name);
            b->setClickingTogglesState (false);
            b->setWantsKeyboardFocus (false);
            b->setToggleState (i == patch->snapshot, juce::dontSendNotification);
            b->setColour (juce::TextButton::buttonOnColourId, colours::accent);
            b->onClick = [this, i] { recallSnapshot (i); };
            b->onContext = [this, i] { snapshotMenu (i); };
            snapshotButtons.add (b);
            addAndMakeVisible (b);
            b->setVisible (! vsMode);
        }
    saveSnapshotButton.setEnabled (engine.activePatch() != nullptr);
    rebuildScenes();
}

void MainComponent::layoutSnapshots()
{
    auto row = snapshotArea.reduced (0, 3);
    row.removeFromLeft (92);
    const int count = snapshotButtons.size();
    const int saveWidth = 96;
    const int each = count == 0 ? 0 : juce::jlimit (56, 140, (row.getWidth() - saveWidth - 6) / count - 6);
    for (auto* b : snapshotButtons)
    {
        b->setBounds (row.removeFromLeft (each));
        row.removeFromLeft (6);
    }
    saveSnapshotButton.setBounds (row.removeFromLeft (saveWidth));

    if (sceneAddButton == nullptr) return;
    auto scenes = sceneArea.reduced (0, 3);
    scenes.removeFromLeft (92);
    const int total = sceneButtons.size();
    const int width = total == 0 ? 0 : juce::jlimit (56, 140, (scenes.getWidth() - 180) / total - 6);
    for (auto* b : sceneButtons)
    {
        b->setBounds (scenes.removeFromLeft (width));
        scenes.removeFromLeft (6);
    }
    sceneAddButton->setBounds (scenes.removeFromLeft (80));
    scenes.removeFromLeft (6);
    sceneStopButton->setBounds (scenes.removeFromLeft (80));
}

// Teclado só para olhar: uma barra por canal de instrumento mostra a faixa de teclas que ele toca.
void MainComponent::drawKeyRanges (juce::Graphics& g, juce::Rectangle<int> area)
{
    constexpr int lowest = 21, highest = 108;   // 88 teclas
    const float whiteWidth = (float) area.getWidth() / 52.0f;
    auto keys = area.removeFromBottom (20).toFloat();
    auto isBlack = [] (int note) { const int n = note % 12; return n == 1 || n == 3 || n == 6 || n == 8 || n == 10; };
    auto xOf = [&] (int note)   // posição da borda esquerda da nota, em teclas brancas
    {
        int whites = 0;
        for (int n = lowest; n < note; ++n) whites += isBlack (n) ? 0 : 1;
        return (float) area.getX() + (float) whites * whiteWidth;
    };

    g.setColour (juce::Colour (0xffd9dbde));
    g.fillRoundedRectangle (keys, 2.0f);
    g.setColour (colours::line);
    for (int n = lowest; n <= highest; ++n)
        if (! isBlack (n)) g.drawVerticalLine ((int) xOf (n), keys.getY(), keys.getBottom());
    for (int n = lowest; n <= highest; ++n)
        if (isBlack (n))
        {
            g.setColour (juce::Colour (0xff25272b));
            g.fillRect (xOf (n) - whiteWidth * 0.3f, keys.getY(), whiteWidth * 0.6f, keys.getHeight() * 0.6f);
        }

    auto* patch = engine.activePatch();
    if (patch == nullptr) return;
    std::vector<std::pair<const Strip*, int>> shown;
    for (int i = 0; i < (int) patch->strips.size(); ++i)
        if (! patch->strips[(size_t) i]->isAudio && ! patch->strips[(size_t) i]->isAux) shown.push_back ({ patch->strips[(size_t) i].get(), i });
    if (shown.empty()) return;
    const float rowHeight = juce::jmin (8.0f, (float) (area.getHeight() - 3) / (float) shown.size());
    float y = (float) area.getBottom() - 3.0f - rowHeight;
    for (auto& [strip, index] : shown)
    {
        const int low = juce::jlimit (lowest, highest, strip->keyLow.load()), high = juce::jlimit (lowest, highest, strip->keyHigh.load());
        if (low <= high)
        {
            const float x0 = xOf (low), x1 = xOf (high) + whiteWidth * (isBlack (high) ? 0.6f : 1.0f);
            g.setColour (channelColour (strip->colour, index).withAlpha (strip->mute ? 0.3f : 1.0f));
            g.fillRoundedRectangle (x0, y, juce::jmax (3.0f, x1 - x0), rowHeight - 1.5f, 2.0f);
        }
        y -= rowHeight;
    }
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
        if (key == juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0)) { vsView->undo(); return true; }
        if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) { if (vsView->deleteSelection()) return true; }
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

// O macOS pode recusar a partida do áudio (ex.: falta de memória) sem avisar o programa:
// sem blocos de áudio não há som nem MIDI. Nesse caso a interface é reaberta sozinha.
void MainComponent::watchAudio()
{
    if (! audioStarted) return;
    const auto now = juce::Time::getMillisecondCounter();
    const auto stopped = U ("Áudio parado. Reabrindo a interface…");
    if (const auto count = engine.callbackCount.load(); count != seenCallbacks)
    {
        seenCallbacks = count;
        audioAliveAt = now;
        if (status == stopped) setStatus ({});
        return;
    }
    if (now - audioAliveAt < 3000 || now < audioRetryAt) return;

    setStatus (stopped);
    devices.closeAudioDevice();
    devices.restartLastAudioDevice();
    if (devices.getCurrentAudioDevice() == nullptr && settings != nullptr)   // nem chegou a abrir
        devices.initialise (2, maxOutputs, settings->getXmlValue ("audio").get(), false);
    audioRetryAt = juce::Time::getMillisecondCounter() + 5000;
}

void MainComponent::timerCallback()
{
    watchAudio();

    // notas gravadas passam para o padrão mesmo com as janelas fechadas
    for (auto* patch : engine.concert->everyPatch())
        for (auto& strip : patch->strips)
            strip->seq.drain();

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
    if (! vsMode && (shownSong != engine.multitrack.song()
                     || (engine.multitrack.song() != nullptr && shownSongTracks != (int) engine.multitrack.song()->tracks.size())))
        rebuildMixer();
    for (auto* strip : songStrips) strip->tick();
    songBar->update();
    updateScenes();
    masterEqButton.setColour (juce::TextButton::buttonColourId, engine.concert->masterEq.active() ? colours::accent.darker (0.4f) : colours::raised);
    updateTopControls();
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

    // barra superior: legendas e medidor do geral
    g.setColour (colours::dim);
    g.setFont (font (9.5f, true));
    g.drawText ("TOCAR EM", playInButton.getX() - 6, 5, playInButton.getWidth() + 12, 12, juce::Justification::centred);
    g.drawText ("OUVIR EM", hearInButton.getX() - 6, 5, hearInButton.getWidth() + 12, 12, juce::Justification::centred);
    g.drawText ("GERAL", masterSlider.getX(), 2, 60, 11, juce::Justification::left);
    drawMeter (g, meterArea.toFloat(), engine.masterPeak, false);

    if (! vsMode)
    {
        g.setColour (colours::dim);
        g.setFont (font (10.5f, true));
        g.drawText ("SNAPSHOTS", snapshotArea.getX(), snapshotArea.getY(), 88, snapshotArea.getHeight(), juce::Justification::centredLeft);
        g.drawText ("CENAS", sceneArea.getX(), sceneArea.getY(), 88, sceneArea.getHeight(), juce::Justification::centredLeft);
        g.setColour (colours::panel);
        g.fillRoundedRectangle (rangesArea.toFloat(), 7.0f);
        g.setColour (colours::dim);
        g.setFont (font (10.5f, true));
        g.drawText ("TECLAS POR CANAL", rangesArea.getX() + 10, rangesArea.getY() + 4, 150, 12, juce::Justification::left);
        drawKeyRanges (g, rangesArea.reduced (10, 6).withTrimmedTop (10));
    }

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
    place (menuButton, 40, 10);
    place (stageButton, 62, 0);
    place (vsButton, 58, 8);
    const auto keyRow = [&top] { return top.withTrimmedTop (7).withTrimmedBottom (0); };
    playInButton.setBounds (keyRow().removeFromLeft (50));
    top.removeFromLeft (54);
    hearInButton.setBounds (keyRow().removeFromLeft (50));
    top.removeFromLeft (64);
    place (bpmSlider, 134, 4);
    place (beatsButton, 44, 4);
    place (tapButton, 44, 4);
    place (metronomeButton, 82, 2);
    place (clickButton, 24, 0);

    auto master = top.removeFromRight (176);
    masterEqButton.setBounds (master.removeFromLeft (30));
    master.removeFromLeft (4);
    masterSlider.setBounds (master);
    meterArea = juce::Rectangle<int> (master.getX() + 6, master.getBottom() + 3, master.getWidth() - 76, 4);
    top.removeFromRight (10);
    panicButton.setBounds (top.removeFromRight (72));
    top.removeFromRight (12);
    lockButton.setBounds (top.removeFromRight (92));

    statusArea = area.removeFromBottom (24);
    sidebarArea = area.removeFromLeft (sidebarWidth);
    auto side = sidebarArea.reduced (8);
    setButton.setBounds (side.removeFromTop (30));
    side.removeFromTop (6);
    auto buttons = side.removeFromBottom (30);
    prevButton.setBounds (buttons.removeFromLeft (70));
    nextButton.setBounds (buttons.removeFromRight (70));
    plusButton.setBounds (buttons.withSizeKeepingCentre (36, 30));
    side.removeFromBottom (6);
    patchList.setBounds (side);

    area.reduce (10, 10);
    displayArea = area.removeFromTop (displayHeight);
    area.removeFromTop (8);

    settingsButton.setBounds (displayArea.getRight() - 146, displayArea.getY() + 10, 134, 26);
    playButton.setBounds (displayArea.getRight() - 252, displayArea.getY() + 10, 100, 26);

    auto addRow = area.removeFromBottom (28);
    addInstrumentButton.setBounds (addRow.removeFromLeft (130));
    addRow.removeFromLeft (6);
    addAuxButton.setBounds (addRow.removeFromLeft (110));
    area.removeFromBottom (6);
    rangesArea = area.removeFromBottom (92);
    area.removeFromBottom (4);
    snapshotArea = area.removeFromBottom (36);
    sceneArea = area.removeFromBottom (36);
    area.removeFromBottom (4);
    auto songRow = area.removeFromTop (38);
    if (songBar != nullptr) songBar->setBounds (songRow);
    area.removeFromTop (6);
    mixerView.setBounds (area);
    layoutSnapshots();

    if (vsView != nullptr)
        vsView->setBounds (getLocalBounds().withTrimmedTop (topHeight + 1).withTrimmedBottom (24));
    rebuildMixer();
}
} // namespace cl
