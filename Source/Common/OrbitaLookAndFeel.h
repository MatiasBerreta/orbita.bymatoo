#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace orbita::ui
{
namespace Colours
{
    inline const juce::Colour bg        { 0xff0a0c10 };
    inline const juce::Colour panel     { 0xff11151b };
    inline const juce::Colour panelHi   { 0xff181d25 };
    inline const juce::Colour stroke    { 0xff232a35 };
    inline const juce::Colour grid      { 0xff1c222b };
    inline const juce::Colour text      { 0xffe9edf2 };
    inline const juce::Colour textDim   { 0xff7d8795 };
    inline const juce::Colour accent    { 0xff3ee6cf };   // cian
    inline const juce::Colour accent2   { 0xff7b8cff };   // violeta azulado
    inline const juce::Colour warn      { 0xffffb547 };
    inline const juce::Colour danger    { 0xffff5468 };
    inline const juce::Colour good      { 0xff5be38a };
}

inline juce::Font font (float height, bool bold = true, float kerning = 0.0f)
{
    auto f = juce::Font (juce::FontOptions (height).withStyle (bold ? "Bold" : "Regular"));
    if (kerning != 0.0f)
        f = f.withExtraKerningFactor (kerning);
    return f;
}

inline void panel (juce::Graphics& g, juce::Rectangle<float> r, const juce::String& title = {})
{
    g.setColour (Colours::panel);
    g.fillRoundedRectangle (r, 10.0f);
    g.setColour (Colours::stroke);
    g.drawRoundedRectangle (r.reduced (0.5f), 10.0f, 1.0f);
    if (title.isNotEmpty())
    {
        g.setColour (Colours::textDim);
        g.setFont (font (11.0f, true, 0.12f));
        g.drawText (title, r.reduced (14.0f, 10.0f).removeFromTop (14.0f), juce::Justification::centredLeft);
    }
}

//==============================================================================
class LookAndFeel : public juce::LookAndFeel_V4
{
public:
    LookAndFeel()
    {
        using namespace juce;
        setColour (TextButton::buttonColourId, Colours::panelHi);
        setColour (TextButton::buttonOnColourId, Colours::accent);
        setColour (TextButton::textColourOffId, Colours::text);
        setColour (TextButton::textColourOnId, Colours::bg);
        setColour (ComboBox::backgroundColourId, Colours::panelHi);
        setColour (ComboBox::textColourId, Colours::text);
        setColour (ComboBox::outlineColourId, Colours::stroke);
        setColour (ComboBox::arrowColourId, Colours::textDim);
        setColour (PopupMenu::backgroundColourId, Colours::panel);
        setColour (PopupMenu::textColourId, Colours::text);
        setColour (PopupMenu::highlightedBackgroundColourId, Colours::panelHi);
        setColour (PopupMenu::highlightedTextColourId, Colours::accent);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        const bool on = b.getToggleState();
        g.setColour (on ? Colours::accent : (over ? Colours::panelHi.brighter (0.08f) : Colours::panelHi));
        if (down) g.setColour (Colours::accent.darker (0.3f));
        g.fillRoundedRectangle (r, 7.0f);
        g.setColour (on ? Colours::accent : Colours::stroke);
        g.drawRoundedRectangle (r, 7.0f, 1.0f);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int h) override { return font (juce::jmin (13.0f, h * 0.42f), true, 0.06f); }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                           float startAngle, float endAngle, juce::Slider& s) override
    {
        using namespace juce;
        const float size = (float) jmin (w, h) - 4.0f;
        auto r = Rectangle<float> ((float) x, (float) y, (float) w, (float) h).withSizeKeepingCentre (size, size);
        const float cx = r.getCentreX(), cy = r.getCentreY(), rad = size * 0.5f;
        const float angle = startAngle + pos * (endAngle - startAngle);

        Path track;
        track.addCentredArc (cx, cy, rad - 3.0f, rad - 3.0f, 0.0f, startAngle, endAngle, true);
        g.setColour (Colours::stroke);
        g.strokePath (track, PathStrokeType (3.0f, PathStrokeType::curved, PathStrokeType::rounded));

        // los parámetros bipolares (mín < 0 < máx) se pintan desde el centro
        const bool bipolar = s.getMinimum() < 0.0 && s.getMaximum() > 0.0;
        const float from = bipolar ? startAngle + (float) s.valueToProportionOfLength (0.0) * (endAngle - startAngle) : startAngle;
        Path value;
        value.addCentredArc (cx, cy, rad - 3.0f, rad - 3.0f, 0.0f, jmin (from, angle), jmax (from, angle), true);
        g.setColour (s.isEnabled() ? Colours::accent : Colours::textDim);
        g.strokePath (value, PathStrokeType (3.0f, PathStrokeType::curved, PathStrokeType::rounded));

        g.setColour (Colours::panelHi);
        g.fillEllipse (r.reduced (8.0f));
        g.setColour (Colours::stroke);
        g.drawEllipse (r.reduced (8.0f), 1.0f);

        const float inner = rad - 12.0f;
        g.setColour (Colours::text);
        g.drawLine (cx + std::sin (angle) * inner * 0.35f, cy - std::cos (angle) * inner * 0.35f,
                    cx + std::sin (angle) * inner, cy - std::cos (angle) * inner, 2.0f);
    }
};
} // namespace orbita::ui
