#pragma once
#include "Host.h"
#include "Theme.h"
#include "Midi.h"

namespace cl
{
class StripView;
class VSView;
class SongBar;
class SongStrip;

class MainComponent : public juce::Component,
                      public MidiHost,
                      private juce::ListBoxModel,
                      private juce::Timer,
                      private juce::MidiKeyboardState::Listener
{
public:
    // Sem dispositivos (testes e capturas) quando `withDevices` é falso.
    explicit MainComponent (bool withDevices);
    ~MainComponent() override;

    Engine engine;
    Host host;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

    void openFile (const juce::File&);
    void requestQuit (std::function<void()> quit);
    void newDemoConcert();
    void showVsDemo();
    bool vsReady() const;   // ondas carregadas (captura de tela)     // usado só pelas capturas
    void showMidiMenu (juce::Component& control, const juce::String& target) override;

    // usados pelas vistas
    int outputCount() const;
    void showDrumMap (Strip&, juce::Component& anchor);
    void showRoll (Strip&);
    void showTracks();
    void sequencerControl (const juce::String& target);
    void showEq (Eq& eq, const juce::String& name);
    void rollMenu (juce::Component& anchor);
    void showStripPanel (Strip&, juce::Component& anchorComp);
    void showStripMenu (Patch&, int stripIndex, juce::Component& anchorComp);
    void showSlotMenu (Patch&, int stripIndex, int slotIndex, juce::Component& anchorComp);
    void openEditor (Slot&, const juce::String& title);
    void choosePlugin (bool instrument, juce::Component& anchorComp, std::function<void (juce::PluginDescription)>);

private:
    struct Row { int set; int patch; };   // patch -1 = cabeçalho do set

    int getNumRows() override { return (int) rows.size(); }
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    void selectedRowsChanged (int) override;
    void listBoxItemClicked (int, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int, const juce::MouseEvent&) override;
    void timerCallback() override;
    void watchAudio();
    juce::uint32 seenCallbacks = 0, audioAliveAt = 0, audioRetryAt = 0;
    bool audioStarted = false;
    void handleNoteOn (juce::MidiKeyboardState*, int, int, float) override;
    void handleNoteOff (juce::MidiKeyboardState*, int, int, float) override;

    void refresh();
    void rebuildRows();
    void rebuildMixer();
    void clearMixer();
    void selectPatch (Patch*);
    void selectIndex (int);
    void step (int delta);
    void stepSet (int delta);
    void programChange (int program);
    int activeIndex() const;
    Set* setOf (Patch*) const;

    void addPatch();
    void addSet();
    void movePatch (int delta);
    void patchMenu (Set&, Patch*);
    void addChannel (Patch&, bool audio);
    void loadSlot (Patch&, Strip&, int index, const juce::PluginDescription&, bool replace);
    void modify (std::function<void()>);
    void closeEditors();

    void newConcert();
    void openDialog();
    void save (bool saveAs, std::function<void()> then = {});
    juce::String snapshot() const;
    void install (std::unique_ptr<Concert>, int index, double bpm);
    void loadXml (std::unique_ptr<juce::XmlElement>, juce::File);
    void confirmDiscard (std::function<void()>);

    juce::PopupMenu fileItems();
    juce::PopupMenu midiItems (const juce::String& target);
    juce::PopupMenu toolsItems();
    void mainMenu();
    void setMode (int mode);          // 0 palco, 1 VS
    Patch* editTarget() const;        // onde os botões "+ instrumento" acrescentam canais
    void keyMenu (bool play);
    void beatsMenu();
    void setMenu();
    void plusMenu();
    void updateTopControls();
    void rebuildSnapshots();
    void layoutSnapshots();
    void rebuildScenes();
    void updateScenes();
    void sceneMenu (int index);
    void sceneControl (const juce::String& target);
    void captureSnapshot (const juce::String& name);
    void recallSnapshot (int index);
    void snapshotMenu (int index);
    void drawKeyRanges (juce::Graphics&, juce::Rectangle<int>);
    void showPatchSettings();
    void showPanel (std::unique_ptr<juce::Component>, juce::Component& anchorComp);
    void closePanel();
    void setVsMode (bool);
    void clickMenu();
    void showTuner();
    void showTool (std::unique_ptr<juce::DocumentWindow>&, const juce::String&, juce::Component*);
    void toggleRecording();
    void togglePlayback();
    void chooseTrack();
    void syncTrack (bool patchChanged);
    void addAux();
    void tap();
    void scanPlugins();
    void openVst3File (bool instrument, std::function<void (juce::PluginDescription)>);
    void scanVst3 (const juce::File&, bool instrument, std::function<void (juce::PluginDescription)>);
    void showAudioSettings();
    void applyController (int cc, int value);
    void learn (const juce::String& target);
    void ask (const juce::String& title, const juce::String& initial, std::function<void (juce::String)>);
    void setStatus (const juce::String&);
    void saveSettings();

    Theme theme;
    const bool devicesEnabled;
    juce::AudioDeviceManager devices;
    std::unique_ptr<juce::PropertiesFile> settings;
    std::unique_ptr<PluginScanner> scanner;

    juce::File file;
    juce::String savedSnapshot, status, learnTarget;
    std::vector<Row> rows;
    std::array<int, 128> lastController {};
    juce::Array<double> taps;
    bool loading = false, vsMode = false, refreshingList = false;
    juce::String loadingText;

    juce::TextButton menuButton, stageButton, vsButton, clickButton, settingsButton, addAuxButton,
                     playInButton, hearInButton, beatsButton, setButton, prevButton, nextButton, plusButton,
                     saveSnapshotButton, addInstrumentButton;
    Assignable<juce::TextButton> playButton, metronomeButton, tapButton, panicButton, lockButton;
    juce::OwnedArray<juce::TextButton> snapshotButtons, sceneButtons;
    std::unique_ptr<juce::TextButton> sceneAddButton, sceneStopButton;
    juce::Slider bpmSlider;
    Assignable<juce::Slider> masterSlider;
    juce::ListBox patchList;
    juce::Viewport mixerView;
    juce::Component mixer;
    juce::OwnedArray<StripView> strips;
    juce::OwnedArray<SongStrip> songStrips;
    std::unique_ptr<SongBar> songBar;
    const void* shownSong = nullptr;
    int shownSongTracks = 0;
    juce::MidiKeyboardState keyboardState;
    std::unique_ptr<juce::Component> overlay;
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<VSView> vsView;
    juce::TooltipWindow tooltips { this };
    juce::Component::SafePointer<juce::CallOutBox> panelBox;
    std::unique_ptr<juce::DocumentWindow> tunerWindow, rollWindow, tracksWindow, eqWindow;
    juce::TextButton masterEqButton { "EQ" };

    juce::Rectangle<int> displayArea, sidebarArea, statusArea, meterArea, snapshotArea, sceneArea, rangesArea;
};
} // namespace cl
