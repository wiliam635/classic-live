#pragma once
// Faixa do arranjador: escolhe o estilo, liga/desliga e troca as partes (Intro, Main, Fill, Ending).
// As notas do estilo saem para canais do mixer marcados com uma faixa do arranjador (Bateria, Baixo…).
#include "Engine.h"
#include "Midi.h"
#include "Theme.h"

namespace cl
{
inline juce::String noteLabel (int note)
{
    static const char* const names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return juce::String (names[note % 12]) + juce::String (note / 12 - 2);   // C3 = 60, como nos teclados
}

// Lista de estilos de uma pasta, na lateral do modo Arranjo.
class StyleBrowser : public juce::Component, private juce::ListBoxModel
{
public:
    StyleBrowser()
    {
        folderButton.setButtonText (U ("Abrir pasta de estilos…"));
        folderButton.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> (U ("Pasta com estilos"), folder.isDirectory() ? folder : juce::File::getSpecialLocation (juce::File::userHomeDirectory));
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [this] (const juce::FileChooser& c)
            {
                if (c.getResult().isDirectory()) { setFolder (c.getResult()); if (onFolder) onFolder (folder); }
            });
        };
        addAndMakeVisible (folderButton);
        search.setTextToShowWhenEmpty (U ("Buscar estilo…"), colours::dim);
        search.onTextChange = [this] { rebuild(); };
        addAndMakeVisible (search);
        list.setModel (this);
        list.setRowHeight (28);
        addAndMakeVisible (list);
    }

    std::function<void (const juce::File&)> onPick;
    std::function<void (const juce::File&)> onFolder;
    juce::File folder, loaded;

    void setFolder (const juce::File& f)
    {
        folder = f;
        all.clear();
        if (f.isDirectory())
            for (auto& file : f.findChildFiles (juce::File::findFiles, true, "*.sty;*.prs;*.sst;*.bcs;*.fps;*.ace;*.sff1;*.sff2"))
                if (! file.getFileName().startsWith ("._")) all.add (file);
        std::sort (all.begin(), all.end(), [] (const juce::File& a, const juce::File& b) { return a.getFileName().compareNatural (b.getFileName()) < 0; });
        rebuild();
    }

    void setLoaded (const juce::File& f) { loaded = f; list.repaint(); }

    void resized() override
    {
        auto area = getLocalBounds();
        folderButton.setBounds (area.removeFromTop (30));
        area.removeFromTop (6);
        search.setBounds (area.removeFromTop (26));
        area.removeFromTop (6);
        list.setBounds (area);
    }

private:
    juce::TextButton folderButton;
    juce::TextEditor search;
    juce::ListBox list;
    juce::Array<juce::File> all, shown;
    std::unique_ptr<juce::FileChooser> chooser;

    static juce::String label (const juce::File& f) { return f.getFileNameWithoutExtension().upToFirstOccurrenceOf (".T", false, false); }

    void rebuild()
    {
        shown.clear();
        const auto text = search.getText().trim();
        for (auto& f : all)
            if (text.isEmpty() || label (f).containsIgnoreCase (text)) shown.add (f);
        list.updateContent();
        list.repaint();
    }

    int getNumRows() override { return shown.size(); }
    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, shown.size())) return;
        const bool isLoaded = shown[row] == loaded;
        if (isLoaded) g.fillAll (colours::accent.withAlpha (0.85f));
        else if (selected) g.fillAll (colours::raised);
        g.setColour (isLoaded ? juce::Colours::white : colours::text);
        g.setFont (font (14.0f, isLoaded));
        g.drawText (label (shown[row]), 10, 0, w - 16, h, juce::Justification::centredLeft);
    }
    void listBoxItemClicked (int row, const juce::MouseEvent&) override
    {
        if (juce::isPositiveAndBelow (row, shown.size()) && onPick) onPick (shown[row]);
    }
};

class ArrangerBar : public juce::Component, private juce::Timer
{
public:
    explicit ArrangerBar (Engine& e) : engine (e)
    {
        auto make = [this] (juce::TextButton& b, const juce::String& text, std::function<void()> click)
        {
            b.setButtonText (text);
            b.onClick = std::move (click);
            b.setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        };
        make (styleButton, U ("Abrir estilo…"), [this] { styleMenu(); });
        styleButton.setTooltip (U ("Estilo de teclado arranjador (.sty, .prs, .sst…)"));
        make (startButton, "Start", [this] { trigger ("arrStart"); });
        startButton.target = "arrStart";
        make (syncButton, "Sync Start", [this] { trigger ("arrSync"); });
        syncButton.target = "arrSync";
        syncButton.setClickingTogglesState (false);
        syncButton.setTooltip (U ("O estilo começa quando você tocar o primeiro acorde"));
        make (splitButton, U ("Divisão ▾"), [this] { splitMenu(); });
        splitButton.setTooltip (U ("Teclas abaixo desta formam o acorde e não tocam som"));
        make (createButton, U ("Criar faixas do estilo"), [this] { if (onCreateChannels) onCreateChannels(); });
        createButton.setTooltip (U ("Cria um canal para cada faixa do estilo (bateria, baixo, acordes…), no concerto"));

        const char* const intros[] { "Intro A", "Intro B", "Intro C" };
        for (int i = 0; i < 3; ++i) { make (intro[i], intros[i], [this, i] { trigger ("arrIntro" + juce::String (i)); }); intro[i].target = "arrIntro" + juce::String (i); }
        for (int i = 0; i < 4; ++i)
        {
            make (mains[i], "Main " + juce::String::charToString ((juce::juce_wchar) ('A' + i)), [this, i] { trigger ("arrMain" + juce::String (i)); });
            mains[i].target = "arrMain" + juce::String (i);
        }
        make (fill, "Fill", [this] { trigger ("arrFill"); });
        fill.target = "arrFill";
        for (int i = 0; i < 3; ++i)
        {
            make (ending[i], "Ending " + juce::String::charToString ((juce::juce_wchar) ('A' + i)), [this, i] { trigger ("arrEnd" + juce::String (i)); });
            ending[i].target = "arrEnd" + juce::String (i);
        }
        for (auto* b : { &startButton, &syncButton, &fill })    b->setColour (juce::TextButton::buttonOnColourId, colours::accent);
        for (auto& b : mains)  b.setColour (juce::TextButton::buttonOnColourId, colours::accent);
        for (auto& b : intro)  b.setColour (juce::TextButton::buttonOnColourId, colours::amber.darker (0.2f));
        for (auto& b : ending) b.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffc0443c));
        startTimerHz (15);
    }

    std::function<void()> onCreateChannels;
    std::function<void (double bpm, int beats)> onStyleTempo;
    std::function<void (const juce::String&)> onMessage;
    std::function<void (const juce::File&)> onLoaded;

    // Comandos (botões, MIDI): "arrStart", "arrSync", "arrIntro0", "arrMain1", "arrFill", "arrEnd2".
    void trigger (const juce::String& command)
    {
        if (engine.concert == nullptr) return;
        auto& arr = engine.concert->arranger;
        if (command == "arrSync") { arr.sync = ! arr.sync; refreshState(); return; }
        const int i = command.retainCharacters ("0123456789").getIntValue();
        const bool sync = arr.sync;
        engine.withArranger ([&] (style::Player& p)
        {
            if (p.style() == nullptr) return;
            if (command == "arrStart") { if (p.state() == style::Player::State::stopped) p.start (sync); else p.stop(); }
            else if (command.startsWith ("arrIntro")) p.startIntro (i);
            else if (command.startsWith ("arrMain"))
            {
                if (p.state() == style::Player::State::stopped) p.requestMain (i);
                else p.requestMain (i);
            }
            else if (command == "arrFill") p.requestFill();
            else if (command.startsWith ("arrEnd")) p.requestEnding (i);
        });
        refreshState();
    }

    bool loadStyle (const juce::File& file)
    {
        juce::String error;
        auto loaded = style::load (file, error);
        if (loaded == nullptr)
        {
            if (onMessage) onMessage (U ("Estilo: ") + error);
            return false;
        }
        engine.withArranger ([&] (style::Player& p) { p.setStyle (loaded); });
        engine.concert->arranger.stylePath = file.getFullPathName();
        if (onLoaded) onLoaded (file);
        if (onStyleTempo)
        {
            const auto* a = loaded->find ("Main A");
            onStyleTempo (loaded->tempo, a != nullptr ? a->beats : 4);
        }
        refreshState();
        return true;
    }

    // Depois de abrir um concerto: aplica o que ele guardou.
    void concertChanged()
    {
        auto& arr = engine.concert->arranger;
        engine.arrangerSplit = arr.split;
        engine.withArranger ([] (style::Player& p) { p.setStyle (nullptr); });
        if (arr.stylePath.isNotEmpty())
        {
            const juce::File file (arr.stylePath);
            if (file.existsAsFile()) loadStyle (file);
            else if (onMessage) onMessage (U ("Estilo não encontrado: ") + file.getFileName());
        }
        refreshState();
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (12, 8);
        auto top = area.removeFromTop (28);
        styleButton.setBounds (top.removeFromLeft (230));
        top.removeFromLeft (8);
        startButton.setBounds (top.removeFromLeft (70));
        top.removeFromLeft (6);
        syncButton.setBounds (top.removeFromLeft (92));
        top.removeFromLeft (16);
        splitButton.setBounds (top.removeFromLeft (128));
        chordArea = top.removeFromLeft (170).withTrimmedLeft (14);
        createButton.setBounds (top.removeFromRight (170));

        area.removeFromTop (8);
        auto row = area.removeFromTop (34);
        auto place = [&row] (juce::Component& c, int w) { c.setBounds (row.removeFromLeft (w)); row.removeFromLeft (6); };
        for (auto& b : intro) place (b, 64);
        row.removeFromLeft (14);
        for (auto& b : mains) place (b, 60);
        row.removeFromLeft (14);
        place (fill, 56);
        row.removeFromLeft (14);
        for (auto& b : ending) place (b, 74);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (colours::panel);
        g.fillRoundedRectangle (getLocalBounds().toFloat(), 7.0f);
        g.setColour (colours::dim);
        g.setFont (font (9.5f, true));
        g.drawText ("ACORDE", chordArea.getX(), chordArea.getY() - 1, 60, 10, juce::Justification::left);
        g.setColour (juce::Colours::white);
        g.setFont (font (17.0f, true));
        g.drawText (chordText, chordArea.getX(), chordArea.getY() + 8, chordArea.getWidth(), 20, juce::Justification::left);
    }

private:
    Engine& engine;
    Assignable<juce::TextButton> startButton, syncButton, fill, intro[3], mains[4], ending[3];
    juce::TextButton styleButton, splitButton, createButton;
    juce::Rectangle<int> chordArea;
    juce::String chordText = "-", lastSection;
    std::unique_ptr<juce::FileChooser> chooser;

    void styleMenu()
    {
        juce::PopupMenu menu;
        menu.addItem (U ("Abrir estilo…"), [this] { openChooser(); });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (styleButton));
    }

    void openChooser()
    {
        juce::File start (engine.concert != nullptr ? engine.concert->arranger.stylePath : juce::String());
        if (! start.getParentDirectory().isDirectory()) start = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
        else start = start.getParentDirectory();
        chooser = std::make_unique<juce::FileChooser> (U ("Escolha um estilo"), start, "*.sty;*.prs;*.sst;*.bcs;*.fps;*.ace;*.sff1;*.sff2");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& c)
        {
            const auto file = c.getResult();
            if (file.existsAsFile()) loadStyle (file);
        });
    }

    void splitMenu()
    {
        juce::PopupMenu menu;
        menu.addSectionHeader (U ("Teclas abaixo de…"));
        for (int n = 48; n <= 66; ++n)
            menu.addItem (noteLabel (n), true, engine.arrangerSplit == n, [this, n]
            {
                engine.arrangerSplit = n;
                engine.concert->arranger.split = n;
                refreshState();
            });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (splitButton));
    }

    void refreshState()
    {
        const auto st = engine.arranger.style();
        const auto name = st != nullptr ? st->name : juce::String();
        const auto text = name.isNotEmpty() ? name + U (" ▾") : U ("Abrir estilo…");
        if (styleButton.getButtonText() != text) styleButton.setButtonText (text);
        splitButton.setButtonText (U ("Divisão ") + noteLabel (engine.arrangerSplit) + U (" ▾"));
        const auto state = engine.arranger.state();
        startButton.setButtonText (state == style::Player::State::stopped ? "Start" : "Stop");
        startButton.setToggleState (state != style::Player::State::stopped, juce::dontSendNotification);
        syncButton.setToggleState (engine.concert != nullptr && engine.concert->arranger.sync, juce::dontSendNotification);
        const auto current = engine.arranger.sectionName();
        for (auto& b : intro)  b.setToggleState (b.getButtonText() == current, juce::dontSendNotification);
        for (int i = 0; i < 4; ++i)
            mains[i].setToggleState (mains[i].getButtonText() == current || (state != style::Player::State::stopped && current.startsWithIgnoreCase ("Fill") && engine.arranger.mainVariation() == i)
                                     || (state == style::Player::State::stopped && engine.arranger.mainVariation() == i), juce::dontSendNotification);
        for (auto& b : ending) b.setToggleState (b.getButtonText() == current, juce::dontSendNotification);
        fill.setToggleState (current.startsWithIgnoreCase ("Fill"), juce::dontSendNotification);
        for (auto* b : { &startButton, &syncButton, &fill })
            b->setEnabled (st != nullptr);
        for (auto& b : intro)  b.setEnabled (st != nullptr && st->find (b.getButtonText()) != nullptr);
        for (auto& b : mains)  b.setEnabled (st != nullptr && st->find (b.getButtonText()) != nullptr);
        for (auto& b : ending) b.setEnabled (st != nullptr && st->find (b.getButtonText()) != nullptr);
        const auto chord = st != nullptr ? style::chordName (engine.arranger.chord()) : juce::String ("-");
        if (chord != chordText) { chordText = chord; repaint (chordArea.expanded (0, 4)); }
    }

    void timerCallback() override { if (isVisible() && engine.concert != nullptr) refreshState(); }
};
} // namespace cl
