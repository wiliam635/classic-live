#pragma once
// Janela do equalizador: curva editável com o mouse, analisador de espectro e ajustes da banda.
#include <juce_dsp/juce_dsp.h>
#include "Eq.h"
#include "Theme.h"

namespace cl
{
inline juce::Colour eqBandColour (int band)
{
    static const juce::uint32 c[] { 0xffff6b6b, 0xffffa94d, 0xffffe066, 0xff8ce99a, 0xff3bc9db, 0xff74a8ff, 0xffb197fc, 0xfff783ac };
    return juce::Colour (c[band % 8]);
}
inline juce::String eqHz (double f)
{
    return f >= 1000.0 ? juce::String (f / 1000.0, f >= 10000.0 ? 1 : 2) + " kHz" : juce::String (juce::roundToInt (f)) + " Hz";
}
inline juce::StringArray eqTypeNames()
{
    return { "Sino", U ("Shelf de graves"), U ("Shelf de agudos"), U ("Corte de graves"), U ("Corte de agudos"),
             U ("Rejeita-faixa"), "Passa-faixa" };
}

struct EqPreset { const char* name; const char* bands; };   // "tipo,freq,ganho,q,inclinação;…"
inline const std::array<EqPreset, 6>& eqPresets()
{
    static const std::array<EqPreset, 6> p { {
        { "Voz: limpar e abrir", "3,90,0,0.71,24;0,300,-2.5,1.2,12;0,3200,2,0.9,12;2,10000,2.5,0.71,12" },
        { "Bumbo com peso",      "3,30,0,0.71,24;0,65,4,1.2,12;0,380,-5,1.4,12;0,3500,3,1,12" },
        { "Baixo firme",         "3,35,0,0.71,24;1,90,2,0.71,12;0,250,-3,1.2,12;0,900,2,1,12" },
        { "Piano no conjunto",   "3,70,0,0.71,12;0,280,-2,0.9,12;0,2500,1.5,0.8,12;2,9000,1.5,0.71,12" },
        { "Violão sem embolar",  "3,110,0,0.71,24;0,220,-3,1.3,12;0,5000,2,0.8,12" },
        { "Pad: abrir espaço",   "3,150,0,0.71,12;0,1800,-3,0.6,12;4,11000,0,0.71,12" } } };
    return p;
}

inline void applyEqPreset (Eq& eq, const char* spec)
{
    eq.reset();
    for (auto& entry : juce::StringArray::fromTokens (juce::String::fromUTF8 (spec), ";", {}))
    {
        const auto f = juce::StringArray::fromTokens (entry, ",", {});
        const int i = eq.addBand (f[0].getIntValue(), f[1].getFloatValue(), f[2].getFloatValue(), f[3].getFloatValue());
        if (i >= 0) eq.bands[(size_t) i].slope = f[4].getIntValue();
    }
}

//==============================================================================
class EqGraph : public juce::Component, private juce::Timer
{
public:
    std::function<void()> onChange;          // banda escolhida ou ajustada
    int selected = -1;
    int analyzer = 3;                        // 0 desligado, 1 antes, 2 depois, 3 antes e depois
    float range = 12.0f;                     // ±dB da curva

    explicit EqGraph (Eq& e) : eq (e)
    {
        window.resize (fftSize);
        juce::dsp::WindowingFunction<float>::fillWindowingTables (window.data(), fftSize, juce::dsp::WindowingFunction<float>::hann, false);
        setWantsKeyboardFocus (true);
        eq.analyse = true;
        startTimerHz (30);
    }
    ~EqGraph() override
    {
        stopTimer();
        eq.analyse = false;
        eq.solo = -1;
    }

    // Lê o áudio que chegou e refaz o espectro (o relógio chama; a captura de tela também).
    void analyse()
    {
        feed (pre, eq.before);
        feed (post, eq.after);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        g.setColour (colours::display);
        g.fillRoundedRectangle (area, 8.0f);
        g.reduceClipRegion (getLocalBounds());
        const auto plot = plotArea();
        const double rate = eq.sampleRate.load();

        g.setFont (font (10.5f));
        for (const double f : { 20.0, 30.0, 40.0, 50.0, 60.0, 70.0, 80.0, 90.0, 100.0, 200.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0, 900.0,
                                1000.0, 2000.0, 3000.0, 4000.0, 5000.0, 6000.0, 7000.0, 8000.0, 9000.0, 10000.0, 20000.0 })
        {
            const bool major = f == 20.0 || f == 50.0 || f == 100.0 || f == 200.0 || f == 500.0 || f == 1000.0 || f == 2000.0
                               || f == 5000.0 || f == 10000.0 || f == 20000.0;
            g.setColour (colours::line.withAlpha (major ? 0.75f : 0.3f));
            g.fillRect (xOf (f), plot.getY(), 1.0f, plot.getHeight());
            if (! major) continue;
            g.setColour (colours::dim);
            g.drawText (f >= 1000.0 ? juce::String ((int) f / 1000) + "k" : juce::String ((int) f),
                        juce::Rectangle<float> (xOf (f) - 20.0f, plot.getBottom() + 2.0f, 40.0f, 14.0f), juce::Justification::centred);
        }
        for (int i = -4; i <= 4; ++i)
        {
            const float db = range * (float) i / 4.0f, y = yOf (db);
            g.setColour (i == 0 ? colours::dim.withAlpha (0.7f) : colours::line.withAlpha (0.45f));
            g.fillRect (plot.getX(), y, plot.getWidth(), 1.0f);
            g.setColour (colours::dim);
            g.drawText ((db > 0 ? "+" : "") + juce::String (juce::roundToInt (db)), juce::Rectangle<float> (4.0f, y - 7.0f, 30.0f, 14.0f),
                        juce::Justification::centredRight);
        }

        if (analyzer & 1) drawSpectrum (g, pre, colours::dim.withAlpha (0.20f), colours::dim.withAlpha (0.45f), false);
        if (analyzer & 2) drawSpectrum (g, post, colours::accent.withAlpha (0.22f), colours::accent.withAlpha (0.85f), true);

        // curvas: uma por banda (preenchida) e a soma
        const int width = (int) plot.getWidth();
        std::vector<double> total ((size_t) juce::jmax (1, width / 2 + 1), 0.0);
        const bool off = eq.bypass.load();
        for (int i = 0; i < eqBands; ++i)
        {
            const auto& b = eq.bands[(size_t) i];
            if (! b.used.load()) continue;
            const auto design = eqDesign (b.type, b.freq, b.gainDb, b.q, b.slope, rate);
            juce::Path curve;
            for (int k = 0; k < (int) total.size(); ++k)
            {
                const float x = juce::jmin (plot.getRight(), plot.getX() + (float) k * 2.0f);
                const double db = juce::Decibels::gainToDecibels (design.magnitude (freqOf (x), rate), -120.0);
                if (b.on.load()) total[(size_t) k] += db;
                const float y = yOf ((float) db);
                if (k == 0) curve.startNewSubPath (x, y); else curve.lineTo (x, y);
            }
            const auto colour = eqBandColour (i).withAlpha (b.on.load() && ! off ? 1.0f : 0.3f);
            auto fill = curve;
            fill.lineTo (plot.getRight(), yOf (0.0f));
            fill.lineTo (plot.getX(), yOf (0.0f));
            fill.closeSubPath();
            g.setColour (colour.withMultipliedAlpha (i == selected ? 0.24f : 0.09f));
            g.fillPath (fill);
            g.setColour (colour.withMultipliedAlpha (i == selected ? 0.9f : 0.45f));
            g.strokePath (curve, juce::PathStrokeType (1.2f));
        }
        juce::Path sum;
        for (int k = 0; k < (int) total.size(); ++k)
        {
            const float x = juce::jmin (plot.getRight(), plot.getX() + (float) k * 2.0f);
            const float y = yOf ((float) total[(size_t) k] + (off ? 0.0f : eq.outputDb.load()));
            if (k == 0) sum.startNewSubPath (x, y); else sum.lineTo (x, y);
        }
        g.setColour (off ? colours::dim : colours::text);
        g.strokePath (sum, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved));

        for (int i = 0; i < eqBands; ++i)
        {
            const auto& b = eq.bands[(size_t) i];
            if (! b.used.load()) continue;
            const auto p = nodeOf (i);
            const auto colour = eqBandColour (i).withAlpha (b.on.load() ? 1.0f : 0.4f);
            const float radius = i == selected ? 11.0f : 9.0f;
            if (i == selected)
            {
                g.setColour (colour.withAlpha (0.3f));
                g.fillEllipse (juce::Rectangle<float> (34.0f, 34.0f).withCentre (p));
            }
            g.setColour (colour);
            g.fillEllipse (juce::Rectangle<float> (radius * 2.0f, radius * 2.0f).withCentre (p));
            g.setColour (colours::display);
            g.setFont (font (11.5f, true));
            g.drawText (juce::String (i + 1), juce::Rectangle<float> (20.0f, 20.0f).withCentre (p), juce::Justification::centred);
        }

        if (mouse.x >= 0.0f && plot.contains (mouse))
        {
            const double f = freqOf (mouse.x);
            const int note = juce::roundToInt (69.0 + 12.0 * std::log2 (f / 440.0));
            g.setColour (colours::text);
            g.setFont (font (12.0f));
            g.drawText (eqHz (f) + "   " + noteLabel (juce::jlimit (0, 127, note)) + "   " + juce::String (dbOf (mouse.y), 1) + " dB",
                        plot.reduced (8.0f, 4.0f).removeFromTop (16.0f), juce::Justification::topRight);
        }
        if (! anyBand())
        {
            g.setColour (colours::dim);
            g.setFont (font (15.0f));
            g.drawText (U ("Dê um duplo clique na curva para criar uma banda"), plot.withTrimmedTop (plot.getHeight() * 0.6f),
                        juce::Justification::centredTop);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override { mouse = e.position; repaint(); }
    void mouseExit (const juce::MouseEvent&) override { mouse = { -1.0f, -1.0f }; repaint(); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        dragging = nodeAt (e.position);
        if (dragging >= 0)
        {
            selected = dragging;
            last = e.position;
            if (e.mods.isPopupMenu()) { showMenu (dragging); dragging = -1; }
        }
        changed();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        mouse = e.position;
        if (dragging < 0) return;
        auto& b = eq.bands[(size_t) dragging];
        const float fine = e.mods.isShiftDown() ? 0.2f : 1.0f;
        const float dx = (e.position.x - last.x) * fine, dy = (e.position.y - last.y) * fine;
        last = e.position;
        if (e.mods.isAltDown() || e.mods.isCommandDown())
            b.q = juce::jlimit (0.1f, 18.0f, b.q.load() * std::exp (-dy * 0.02f));
        else
        {
            b.freq = (float) juce::jlimit (20.0, 20000.0, freqOf (xOf (b.freq.load()) + dx));
            if (eqHasGain (b.type))
                b.gainDb = juce::jlimit (-24.0f, 24.0f, b.gainDb.load() - dy * 2.0f * range / plotArea().getHeight());
            else if (b.type != eqType::notch)
                b.q = juce::jlimit (0.1f, 18.0f, b.q.load() * std::exp (-dy * 0.012f));
        }
        changed();
    }

    void mouseUp (const juce::MouseEvent&) override { dragging = -1; }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (const int node = nodeAt (e.position); node >= 0)
        {
            eq.bands[(size_t) node].gainDb = 0.0f;
            changed();
            return;
        }
        const double f = freqOf (e.position.x);
        const int type = f < 40.0 ? eqType::lowCut : f > 14000.0 ? eqType::highCut : eqType::bell;
        const float gain = type == eqType::bell ? juce::jlimit (-24.0f, 24.0f, dbOf (e.position.y)) : 0.0f;
        const int i = eq.addBand (type, (float) f, gain, type == eqType::bell ? 1.0f : 0.71f);
        if (i >= 0) selected = i;
        changed();
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        const int node = nodeAt (e.position) >= 0 ? nodeAt (e.position) : selected;
        if (node < 0 || ! eq.bands[(size_t) node].used.load()) return;
        auto& b = eq.bands[(size_t) node];
        selected = node;
        b.q = juce::jlimit (0.1f, 18.0f, b.q.load() * std::exp (wheel.deltaY * 1.2f));
        changed();
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if ((key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey) && selected >= 0)
        {
            removeBand (selected);
            return true;
        }
        return false;
    }

    void removeBand (int i)
    {
        if (! juce::isPositiveAndBelow (i, eqBands)) return;
        eq.bands[(size_t) i].used = false;
        if (eq.solo.load() == i) eq.solo = -1;
        if (selected == i) selected = -1;
        changed();
    }

    void showMenu (int i)
    {
        auto& b = eq.bands[(size_t) i];
        juce::Component::SafePointer<EqGraph> safe (this);
        auto set = [safe] (std::function<void()> f) { return [safe, f] { if (safe != nullptr) { f(); safe->changed(); } }; };
        juce::PopupMenu menu;
        menu.addSectionHeader ("Banda " + juce::String (i + 1) + "  ·  " + eqHz (b.freq));
        const auto names = eqTypeNames();
        for (int t = 0; t < eqType::count; ++t)
            menu.addItem (names[t], true, b.type == t, set ([&b, t] { b.type = t; }));
        menu.addSeparator();
        juce::PopupMenu slopes, places;
        for (int s : { 12, 24, 36, 48 })
            slopes.addItem (juce::String (s) + " dB por oitava", true, b.slope == s, set ([&b, s] { b.slope = s; }));
        const char* const placeNames[] { "Estéreo", "Só a esquerda", "Só a direita", "Só o centro (Mid)", "Só os lados (Side)" };
        for (int p = 0; p < eqPlace::count; ++p)
            places.addItem (U (placeNames[p]), true, b.place == p, set ([&b, p] { b.place = p; }));
        menu.addSubMenu (U ("Inclinação do corte"), slopes, eqIsCut (b.type));
        menu.addSubMenu (U ("Onde age"), places);
        menu.addItem (b.on.load() ? "Desligar a banda" : "Ligar a banda", set ([&b] { b.on = ! b.on.load(); }));
        menu.addItem ("Apagar a banda", [safe, i] { if (safe != nullptr) safe->removeBand (i); });
        menu.showMenuAsync (juce::PopupMenu::Options());
    }

    void changed()
    {
        repaint();
        if (onChange) onChange();
    }

private:
    static constexpr int fftOrder = 12, fftSize = 1 << fftOrder;
    struct Spectrum
    {
        std::array<float, fftSize> ring {};
        std::array<float, fftSize / 2> db {}, peak {};
        int write = 0;
        bool ready = false;
    };

    Eq& eq;
    juce::dsp::FFT fft { fftOrder };
    std::vector<float> window;
    std::array<float, fftSize * 2> work {};
    Spectrum pre, post;
    juce::Point<float> mouse { -1.0f, -1.0f }, last;
    int dragging = -1;

    juce::Rectangle<float> plotArea() const { return getLocalBounds().toFloat().withTrimmedLeft (40.0f).withTrimmedRight (12.0f).withTrimmedTop (10.0f).withTrimmedBottom (20.0f); }
    float xOf (double f) const { const auto p = plotArea(); return p.getX() + p.getWidth() * (float) (std::log (f / 20.0) / std::log (1000.0)); }
    double freqOf (float x) const { const auto p = plotArea(); return 20.0 * std::pow (1000.0, juce::jlimit (0.0f, 1.0f, (x - p.getX()) / p.getWidth())); }
    float yOf (float db) const { const auto p = plotArea(); return p.getCentreY() - db / range * p.getHeight() * 0.5f; }
    float dbOf (float y) const { const auto p = plotArea(); return (p.getCentreY() - y) / (p.getHeight() * 0.5f) * range; }

    bool anyBand() const
    {
        for (auto& b : eq.bands)
            if (b.used.load()) return true;
        return false;
    }

    juce::Point<float> nodeOf (int i) const
    {
        const auto& b = eq.bands[(size_t) i];
        const auto p = plotArea();
        return { xOf (b.freq.load()), juce::jlimit (p.getY(), p.getBottom(), yOf (eqHasGain (b.type) ? b.gainDb.load() : 0.0f)) };
    }

    int nodeAt (juce::Point<float> at) const
    {
        if (selected >= 0 && eq.bands[(size_t) selected].used.load() && nodeOf (selected).getDistanceFrom (at) < 14.0f) return selected;
        for (int i = 0; i < eqBands; ++i)
            if (eq.bands[(size_t) i].used.load() && nodeOf (i).getDistanceFrom (at) < 14.0f) return i;
        return -1;
    }

    void feed (Spectrum& s, SpectrumTap& tap)
    {
        float block[1024];
        for (int got = tap.pull (block, 1024); got > 0; got = tap.pull (block, 1024))
            for (int i = 0; i < got; ++i)
            {
                s.ring[(size_t) s.write] = block[i];
                s.write = (s.write + 1) % fftSize;
            }
        for (int i = 0; i < fftSize; ++i) work[(size_t) i] = s.ring[(size_t) ((s.write + i) % fftSize)] * window[(size_t) i];
        std::fill (work.begin() + fftSize, work.end(), 0.0f);
        fft.performFrequencyOnlyForwardTransform (work.data());
        for (int k = 0; k < fftSize / 2; ++k)
        {
            const float db = juce::Decibels::gainToDecibels (work[(size_t) k] * 4.0f / fftSize, -120.0f);
            auto& shown = s.db[(size_t) k];
            shown = ! s.ready ? db : db > shown ? shown + (db - shown) * 0.7f : juce::jmax (db, shown - 1.4f);
            s.peak[(size_t) k] = ! s.ready ? db : juce::jmax (shown, s.peak[(size_t) k] - 0.25f);
        }
        s.ready = true;
        // o anel zera quando o áudio para, para o gráfico descer em vez de congelar
        for (int i = 0; i < 1600; ++i)
        {
            s.ring[(size_t) s.write] *= 0.999f;
            s.write = (s.write + 1) % fftSize;
        }
    }

    // Nível mostrado numa frequência: nos graves interpola entre raias, nos agudos pega a maior do intervalo.
    float levelAt (const std::array<float, fftSize / 2>& values, double f0, double f1) const
    {
        const double perBin = eq.sampleRate.load() / fftSize;
        const double a = f0 / perBin, b = f1 / perBin;
        const int last_ = fftSize / 2 - 2;
        if (b - a <= 1.0)
        {
            const int k = juce::jlimit (0, last_, (int) a);
            const float t = (float) juce::jlimit (0.0, 1.0, a - k);
            return values[(size_t) k] + t * (values[(size_t) k + 1] - values[(size_t) k]);
        }
        float best = -120.0f;
        for (int k = juce::jlimit (0, last_, (int) a); k <= juce::jlimit (0, last_, (int) b); ++k) best = juce::jmax (best, values[(size_t) k]);
        return best;
    }

    void drawSpectrum (juce::Graphics& g, const Spectrum& s, juce::Colour fill, juce::Colour edge, bool peaks)
    {
        if (! s.ready) return;
        const auto plot = plotArea();
        auto trace = [&] (const std::array<float, fftSize / 2>& values)
        {
            juce::Path path;
            for (float x = plot.getX(); x <= plot.getRight(); x += 2.0f)
            {
                const double f0 = freqOf (x), f1 = freqOf (x + 2.0f);
                // inclinação de 4,5 dB por oitava: música equilibrada aparece "de pé"
                const float db = levelAt (values, f0, f1) + 4.5f * (float) std::log2 (f0 / 1000.0);
                const float y = juce::jmap (juce::jlimit (-84.0f, 0.0f, db), -84.0f, 0.0f, plot.getBottom(), plot.getY());
                if (x == plot.getX()) path.startNewSubPath (x, y); else path.lineTo (x, y);
            }
            return path;
        };
        const auto line = trace (s.db);
        auto area = line;
        area.lineTo (plot.getRight(), plot.getBottom());
        area.lineTo (plot.getX(), plot.getBottom());
        area.closeSubPath();
        g.setColour (fill);
        g.fillPath (area);
        g.setColour (edge);
        g.strokePath (line, juce::PathStrokeType (1.0f));
        if (peaks)
        {
            g.setColour (edge.withMultipliedAlpha (0.4f));
            g.strokePath (trace (s.peak), juce::PathStrokeType (0.8f));
        }
    }

    void timerCallback() override { analyse(); }
};

//==============================================================================
class EqPanel : public juce::Component
{
public:
    EqPanel (Eq& e, const juce::String& name) : eq (e), graph (e), title (name)
    {
        addAndMakeVisible (graph);
        graph.onChange = [this] { refresh(); };
        for (int i = 0; i < eqBands; ++i)
            if (eq.bands[(size_t) i].used.load()) { graph.selected = i; break; }

        auto button = [this] (juce::TextButton& b, const juce::String& text, const juce::String& tip, std::function<void()> action)
        {
            b.setButtonText (text);
            b.setTooltip (tip);
            b.onClick = std::move (action);
            addAndMakeVisible (b);
        };
        button (presets, U ("Predefinições ▾"), {}, [this] { presetMenu(); });
        button (ab, "A / B", U ("Alterna entre duas versões do ajuste para comparar"), [this] { swapAB(); });
        button (bypass, "Bypass", U ("Desliga o EQ para comparar com o som original"), [this] { eq.bypass = ! eq.bypass.load(); refresh(); });
        button (solo, U ("Ouvir a faixa"), U ("Toca só a região desta banda, para achar o problema"),
                [this] { eq.solo = eq.solo.load() == graph.selected ? -1 : graph.selected; refresh(); });
        button (power, "Ligada", {}, [this] { if (auto* b = band()) { b->on = ! b->on.load(); graph.changed(); } });
        button (remove, "Apagar", {}, [this] { graph.removeBand (graph.selected); });
        button (add, "+ Banda", {}, [this]
        {
            const int i = eq.addBand (eqType::bell, 1000.0f);
            if (i >= 0) graph.selected = i;
            graph.changed();
        });
        for (int i = 0; i < eqBands; ++i)
        {
            auto& chip = chips[(size_t) i];
            button (chip, juce::String (i + 1), {}, [this, i] { graph.selected = i; graph.changed(); });
        }

        analyzer.addItemList ({ "Analisador desligado", "Espectro antes", "Espectro depois", "Antes e depois" }, 1);
        analyzer.setSelectedItemIndex (3, juce::dontSendNotification);
        analyzer.onChange = [this] { graph.analyzer = analyzer.getSelectedItemIndex(); graph.repaint(); };
        ranges.addItemList ({ U ("± 6 dB"), U ("± 12 dB"), U ("± 24 dB") }, 1);
        ranges.setSelectedItemIndex (1, juce::dontSendNotification);
        ranges.onChange = [this] { const float v[] { 6.0f, 12.0f, 24.0f }; graph.range = v[juce::jlimit (0, 2, ranges.getSelectedItemIndex())]; graph.repaint(); };
        type.addItemList (eqTypeNames(), 1);
        type.onChange = [this] { if (auto* b = band()) { b->type = type.getSelectedItemIndex(); graph.changed(); } };
        slope.addItemList ({ "12 dB/oit", "24 dB/oit", "36 dB/oit", "48 dB/oit" }, 1);
        slope.onChange = [this] { if (auto* b = band()) { b->slope = 12 * (slope.getSelectedItemIndex() + 1); graph.changed(); } };
        place.addItemList ({ U ("Estéreo"), "Esquerda", "Direita", "Centro (Mid)", "Lados (Side)" }, 1);
        place.onChange = [this] { if (auto* b = band()) { b->place = place.getSelectedItemIndex(); graph.changed(); } };
        for (auto* box : { &analyzer, &ranges, &type, &slope, &place }) addAndMakeVisible (box);

        auto value = [this] (juce::Slider& s, double lo, double hi, double step, double middle, double reset, std::function<void (double)> set)
        {
            s.setSliderStyle (juce::Slider::LinearBar);
            s.setRange (lo, hi, step);
            if (middle > lo) s.setSkewFactorFromMidPoint (middle);
            s.setDoubleClickReturnValue (true, reset);
            s.setColour (juce::Slider::trackColourId, colours::accent.withAlpha (0.35f));
            s.onValueChange = [&s, set] { set (s.getValue()); };
            addAndMakeVisible (s);
        };
        value (freq, 20.0, 20000.0, 0.1, 630.0, 1000.0, [this] (double v) { if (auto* b = band()) { b->freq = (float) v; graph.changed(); } });
        value (gain, -24.0, 24.0, 0.1, -100.0, 0.0, [this] (double v) { if (auto* b = band()) { b->gainDb = (float) v; graph.changed(); } });
        value (q, 0.1, 18.0, 0.01, 1.0, 1.0, [this] (double v) { if (auto* b = band()) { b->q = (float) v; graph.changed(); } });
        value (output, -24.0, 24.0, 0.1, -100.0, 0.0, [this] (double v) { eq.outputDb = (float) v; graph.repaint(); });
        freq.textFromValueFunction = [] (double v) { return eqHz (v); };
        freq.valueFromTextFunction = [] (const juce::String& t) { return t.getDoubleValue() * (t.containsIgnoreCase ("k") ? 1000.0 : 1.0); };
        gain.textFromValueFunction = output.textFromValueFunction = [] (double v) { return (v > 0 ? "+" : "") + juce::String (v, 1) + " dB"; };
        q.textFromValueFunction = [] (double v) { return "Q " + juce::String (v, 2); };
        output.setValue (eq.outputDb.load(), juce::dontSendNotification);
        output.updateText();

        setSize (1080, 640);
        refresh();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (colours::background);
        g.setColour (colours::text);
        g.setFont (font (18.0f, true));
        g.drawText (title, titleArea, juce::Justification::centredLeft);
        g.setColour (colours::dim);
        g.setFont (font (11.0f, true));
        g.drawText (U ("SAÍDA"), outputLabel, juce::Justification::centredRight);
        g.setColour (colours::panel);
        g.fillRoundedRectangle (bandArea.toFloat(), 8.0f);
        g.setColour (colours::dim);
        const std::pair<const juce::Component*, const char*> captions[] { { &type, "TIPO" }, { &freq, "FREQUÊNCIA" }, { &gain, "GANHO" },
                                                                          { &q, "LARGURA (Q)" }, { &slope, "INCLINAÇÃO" }, { &place, "ONDE AGE" } };
        for (auto& [c, text] : captions)
            g.drawText (U (text), c->getX(), c->getY() - 16, c->getWidth(), 14, juce::Justification::centredLeft);
        g.setFont (font (11.5f));
        g.drawText (U ("Duplo clique cria uma banda · arraste para frequência e ganho · roda do mouse ou Alt+arraste muda o Q · Shift ajusta fino · botão direito abre as opções"),
                    hintArea, juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (12);
        auto top = area.removeFromTop (30);
        bypass.setBounds (top.removeFromRight (84));
        top.removeFromRight (14);
        output.setBounds (top.removeFromRight (120));
        outputLabel = top.removeFromRight (52).withTrimmedRight (8);
        top.removeFromRight (10);
        ranges.setBounds (top.removeFromRight (100));
        top.removeFromRight (8);
        analyzer.setBounds (top.removeFromRight (180));
        top.removeFromRight (8);
        ab.setBounds (top.removeFromRight (60));
        top.removeFromRight (8);
        presets.setBounds (top.removeFromRight (140));
        titleArea = top;
        area.removeFromTop (10);
        hintArea = area.removeFromBottom (18);
        area.removeFromBottom (4);
        bandArea = area.removeFromBottom (92);
        area.removeFromBottom (8);
        graph.setBounds (area);

        auto inner = bandArea.reduced (10, 8);
        auto row = inner.removeFromTop (24);
        for (auto& chip : chips) { chip.setBounds (row.removeFromLeft (32)); row.removeFromLeft (4); }
        row.removeFromLeft (8);
        add.setBounds (row.removeFromLeft (80));
        remove.setBounds (row.removeFromRight (76));
        row.removeFromRight (6);
        power.setBounds (row.removeFromRight (84));
        row.removeFromRight (6);
        solo.setBounds (row.removeFromRight (110));
        inner.removeFromTop (22);
        row = inner.removeFromTop (28);
        auto place_ = [&row] (juce::Component& c, int width) { c.setBounds (row.removeFromLeft (width)); row.removeFromLeft (10); };
        place_ (type, 170);
        place_ (freq, 210);
        place_ (gain, 180);
        place_ (q, 150);
        place_ (slope, 110);
        place_ (place, 160);
    }

    EqGraph& analyserView() { return graph; }

private:
    Eq& eq;
    EqGraph graph;
    juce::String title;
    std::unique_ptr<Eq> other;
    juce::TextButton presets, ab, bypass, solo, power, remove, add;
    std::array<juce::TextButton, eqBands> chips;
    juce::ComboBox analyzer, ranges, type, slope, place;
    juce::Slider freq, gain, q, output;
    juce::Rectangle<int> titleArea, bandArea, hintArea, outputLabel;

    EqBand* band()
    {
        const int i = graph.selected;
        return juce::isPositiveAndBelow (i, eqBands) && eq.bands[(size_t) i].used.load() ? &eq.bands[(size_t) i] : nullptr;
    }

    void refresh()
    {
        auto* b = band();
        if (eq.solo.load() >= 0 && eq.solo.load() != graph.selected) eq.solo = -1;
        for (int i = 0; i < eqBands; ++i)
        {
            const bool used = eq.bands[(size_t) i].used.load();
            auto& chip = chips[(size_t) i];
            chip.setEnabled (used);
            chip.setColour (juce::TextButton::buttonColourId, ! used ? colours::display
                                : i == graph.selected ? eqBandColour (i).darker (0.25f) : eqBandColour (i).darker (1.6f));
        }
        for (juce::Component* c : { (juce::Component*) &type, (juce::Component*) &freq, (juce::Component*) &gain, (juce::Component*) &q,
                                    (juce::Component*) &slope, (juce::Component*) &place, (juce::Component*) &solo,
                                    (juce::Component*) &power, (juce::Component*) &remove })
            c->setEnabled (b != nullptr);
        bypass.setColour (juce::TextButton::buttonColourId, eq.bypass.load() ? colours::amber.darker (0.4f) : colours::raised);
        solo.setColour (juce::TextButton::buttonColourId, eq.solo.load() >= 0 ? colours::amber.darker (0.4f) : colours::raised);
        output.setValue (eq.outputDb.load(), juce::dontSendNotification);
        if (b == nullptr) { repaint(); return; }
        type.setSelectedItemIndex (b->type, juce::dontSendNotification);
        freq.setValue (b->freq, juce::dontSendNotification);
        gain.setValue (b->gainDb, juce::dontSendNotification);
        q.setValue (b->q, juce::dontSendNotification);
        slope.setSelectedItemIndex (b->slope / 12 - 1, juce::dontSendNotification);
        place.setSelectedItemIndex (b->place, juce::dontSendNotification);
        gain.setEnabled (eqHasGain (b->type));
        slope.setEnabled (eqIsCut (b->type));
        power.setButtonText (b->on.load() ? "Ligada" : "Desligada");
        freq.updateText(); gain.updateText(); q.updateText(); output.updateText();
    }

    void presetMenu()
    {
        juce::PopupMenu menu;
        juce::Component::SafePointer<EqPanel> safe (this);
        menu.addItem (U ("Plano (limpar tudo)"), [safe] { if (safe != nullptr) { safe->eq.reset(); safe->graph.selected = -1; safe->graph.changed(); } });
        menu.addSeparator();
        for (auto& preset : eqPresets())
            menu.addItem (U (preset.name), [safe, spec = preset.bands]
            {
                if (safe == nullptr) return;
                applyEqPreset (safe->eq, spec);
                safe->graph.selected = 0;
                safe->graph.changed();
            });
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (presets));
    }

    void swapAB()
    {
        auto current = std::make_unique<Eq>();
        current->copyFrom (eq);
        if (other == nullptr) { other = std::move (current); ab.setButtonText ("B / A"); return; }   // B começa igual ao A
        eq.copyFrom (*other);
        other = std::move (current);
        ab.setButtonText (ab.getButtonText() == "A / B" ? "B / A" : "A / B");
        graph.changed();
    }
};
} // namespace cl
