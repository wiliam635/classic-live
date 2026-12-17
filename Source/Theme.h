#pragma once
// Tema escuro de palco.
#include <juce_audio_utils/juce_audio_utils.h>
#include "Common.h"

namespace cl
{
namespace colours
{
    const juce::Colour background { 0xff161719 }, panel { 0xff222427 }, raised { 0xff2e3135 }, line { 0xff3c4046 },
                       text { 0xffe9eaec }, dim { 0xff969ba3 }, accent { 0xff3d9bff }, green { 0xff4cd07a },
                       amber { 0xffffb23e }, red { 0xffff5a52 }, display { 0xff0b0d10 };
}

// Cores dos canais, na ordem em que são usadas quando o canal não tem cor escolhida.
inline const juce::uint32 channelPalette[] { 0xfff29a2e, 0xff2fcf6c, 0xff3f74f5, 0xffb26bf5, 0xfff55fc2, 0xff27c4d8, 0xffe8d44d, 0xffef5f55 };
constexpr int numChannelColours = 8;
inline juce::Colour channelColour (juce::uint32 chosen, int index)
{
    return juce::Colour (chosen != 0 ? chosen : channelPalette[(size_t) (index % numChannelColours)]);
}

inline juce::Font font (float height, bool bold = false)
{
    return juce::Font (juce::FontOptions (height, bold ? juce::Font::bold : juce::Font::plain));
}

// Escala em dB ao lado de um fader vertical (dentro de `area`, alinhada ao curso do fader).
inline void drawFaderScale (juce::Graphics& g, const juce::Slider& fader, juce::Rectangle<int> area)
{
    g.setFont (font (9.5f));
    for (const double db : { 12.0, 6.0, 0.0, -6.0, -12.0, -18.0, -24.0, -30.0, -40.0, -60.0 })
    {
        if (db < fader.getMinimum() || db > fader.getMaximum()) continue;
        const int y = fader.getY() + (int) fader.getPositionOfValue (db);
        g.setColour (db == 0.0 ? colours::text : colours::dim);
        g.fillRect (area.getX(), y, 4, 1);
        g.drawText (juce::String ((int) std::abs (db)), area.getX() + 5, y - 6, area.getWidth() - 5, 12, juce::Justification::left);
    }
}

class Theme : public juce::LookAndFeel_V4
{
public:
    Theme()
    {
        using namespace colours;
        setColour (juce::ResizableWindow::backgroundColourId, background);
        setColour (juce::DocumentWindow::textColourId, text);
        setColour (juce::TextButton::buttonColourId, raised);
        setColour (juce::ToggleButton::tickColourId, green);
        setColour (juce::ToggleButton::tickDisabledColourId, dim);
        setColour (juce::ToggleButton::textColourId, text);
        setColour (juce::TextButton::buttonOnColourId, accent);
        setColour (juce::TextButton::textColourOffId, text);
        setColour (juce::TextButton::textColourOnId, juce::Colours::white);
        setColour (juce::ComboBox::backgroundColourId, raised);
        setColour (juce::ComboBox::outlineColourId, line);
        setColour (juce::PopupMenu::backgroundColourId, panel);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, accent);
        setColour (juce::ListBox::backgroundColourId, panel);
        setColour (juce::Slider::rotarySliderFillColourId, accent);
        setColour (juce::Slider::rotarySliderOutlineColourId, line);
        setColour (juce::Slider::thumbColourId, text);
        setColour (juce::Slider::trackColourId, accent);
        setColour (juce::Slider::backgroundColourId, display);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::textBoxTextColourId, dim);
        setColour (juce::Label::textColourId, text);
        setColour (juce::AlertWindow::backgroundColourId, panel);
        setColour (juce::AlertWindow::textColourId, text);
        setColour (juce::AlertWindow::outlineColourId, line);
        setColour (juce::TextEditor::backgroundColourId, display);
        setColour (juce::ScrollBar::thumbColourId, line.brighter (0.3f));
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour& colour,
                               bool over, bool down) override
    {
        auto area = b.getLocalBounds().toFloat().reduced (0.5f);
        auto fill = colour;
        if (down) fill = fill.darker (0.25f); else if (over) fill = fill.brighter (0.12f);
        g.setColour (fill.withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.5f));
        g.fillRoundedRectangle (area, 5.0f);
        g.setColour (colours::line);
        g.drawRoundedRectangle (area, 5.0f, 1.0f);
    }

    // Fader vertical: trilho escuro e botão (capa) com ranhuras, como numa mesa.
    int getSliderThumbRadius (juce::Slider& s) override
    {
        if (s.getSliderStyle() == juce::Slider::LinearVertical)
            return juce::jlimit (9, 17, s.getHeight() / 8);
        return LookAndFeel_V4::getSliderThumbRadius (s);
    }

    void drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                           juce::Slider::SliderStyle style, juce::Slider& s) override
    {
        if (style == juce::Slider::LinearHorizontal)
        {
            const float cy = (float) y + (float) h * 0.5f;
            g.setColour (juce::Colours::black);
            g.fillRoundedRectangle ((float) x, cy - 2.5f, (float) w, 5.0f, 2.0f);
            g.setColour (colours::accent.withAlpha (s.isEnabled() ? 0.9f : 0.2f));
            g.fillRoundedRectangle ((float) x, cy - 2.0f, juce::jmax (0.0f, pos - (float) x), 4.0f, 2.0f);
            const juce::Rectangle<float> cap (pos - 7.0f, cy - 11.0f, 14.0f, 22.0f);
            g.setColour (juce::Colours::black.withAlpha (0.5f));
            g.fillRoundedRectangle (cap.translated (0.0f, 2.0f), 3.0f);
            g.setGradientFill ({ juce::Colour (0xffd9dbde), cap.getX(), cap.getY(),
                                 juce::Colour (0xff6f737a), cap.getX(), cap.getBottom(), false });
            g.fillRoundedRectangle (cap, 3.0f);
            g.setColour (juce::Colours::white);
            g.fillRect (pos - 1.0f, cap.getY() + 2.0f, 2.0f, cap.getHeight() - 4.0f);
            return;
        }
        if (style != juce::Slider::LinearVertical)
        {
            LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, minPos, maxPos, style, s);
            return;
        }
        const float cx = (float) x + (float) w * 0.5f;
        g.setColour (juce::Colours::black);
        g.fillRoundedRectangle (cx - 2.5f, (float) y, 5.0f, (float) h, 2.0f);
        const juce::Colour fill = s.getProperties().contains ("colour") ? juce::Colour ((juce::uint32) (int) s.getProperties()["colour"])
                                                                         : colours::accent;
        g.setColour (fill.withAlpha (s.isEnabled() ? 0.9f : 0.2f));
        g.fillRoundedRectangle (cx - 2.0f, pos, 4.0f, (float) (y + h) - pos, 2.0f);

        const float capH = (float) getSliderThumbRadius (s) * 2.0f, capW = juce::jmin ((float) w - 2.0f, 30.0f);
        const juce::Rectangle<float> cap (cx - capW * 0.5f, pos - capH * 0.5f, capW, capH);
        g.setColour (juce::Colours::black.withAlpha (0.5f));
        g.fillRoundedRectangle (cap.translated (0.0f, 2.0f), 3.0f);
        g.setGradientFill ({ juce::Colour (0xffd9dbde), cap.getX(), cap.getY(),
                             juce::Colour (0xff6f737a), cap.getX(), cap.getBottom(), false });
        g.fillRoundedRectangle (cap, 3.0f);
        g.setColour (juce::Colours::black.withAlpha (0.35f));
        for (float line = cap.getY() + 4.0f; line < cap.getBottom() - 3.0f; line += 3.0f)
            g.fillRect (cap.getX() + 3.0f, line, cap.getWidth() - 6.0f, 1.0f);
        g.setColour (juce::Colours::white);
        g.fillRect (cap.getX() + 2.0f, pos - 1.0f, cap.getWidth() - 4.0f, 2.0f);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int height) override
    {
        return font (juce::jmin (14.0f, (float) height * 0.6f));
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float start, float end,
                           juce::Slider& s) override
    {
        auto area = juce::Rectangle<int> (x, y, w, h).toFloat().reduced (3.0f);
        const float radius = juce::jmin (area.getWidth(), area.getHeight()) * 0.5f;
        const auto centre = area.getCentre();
        const float angle = start + pos * (end - start), thickness = juce::jmax (2.5f, radius * 0.14f);
        juce::Path back, value;
        back.addCentredArc (centre.x, centre.y, radius - thickness, radius - thickness, 0, start, end, true);
        value.addCentredArc (centre.x, centre.y, radius - thickness, radius - thickness, 0, start, angle, true);
        const juce::PathStrokeType stroke (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        g.setColour (colours::line);
        g.strokePath (back, stroke);
        g.setColour (s.isEnabled() ? colours::accent : colours::line);
        g.strokePath (value, stroke);
        const float body = radius - thickness * 2.2f;
        g.setGradientFill ({ colours::raised.brighter (0.25f), centre.x, centre.y - body,
                             colours::raised.darker (0.35f), centre.x, centre.y + body, false });
        g.fillEllipse (centre.x - body, centre.y - body, body * 2, body * 2);
        g.setColour (s.isEnabled() ? colours::text : colours::dim);
        g.drawLine ({ centre.getPointOnCircumference (body * 0.35f, angle),
                      centre.getPointOnCircumference (body * 0.9f, angle) }, 2.5f);
    }
};
} // namespace cl
