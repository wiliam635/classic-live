#pragma once
// Tema escuro de palco.
#include <juce_audio_utils/juce_audio_utils.h>
#include "BuiltIns.h"

namespace cl
{
namespace colours
{
    const juce::Colour background { 0xff161719 }, panel { 0xff222427 }, raised { 0xff2e3135 }, line { 0xff3c4046 },
                       text { 0xffe9eaec }, dim { 0xff969ba3 }, accent { 0xff3d9bff }, green { 0xff4cd07a },
                       amber { 0xffffb23e }, red { 0xffff5a52 }, display { 0xff0b0d10 };
}

inline juce::Font font (float height, bool bold = false)
{
    return juce::Font (juce::FontOptions (height, bold ? juce::Font::bold : juce::Font::plain));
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
