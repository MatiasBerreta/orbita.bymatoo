#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "OrbitaLookAndFeel.h"

namespace orbita::ui
{
// Perilla con nombre arriba y valor abajo, enganchada a un parámetro.
class Knob : public juce::Component, public juce::SettableTooltipClient
{
public:
    Knob (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::String& title,
          std::function<juce::String (double)> formatter = {})
        : name (title), format (std::move (formatter))
    {
        slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        slider.setPopupDisplayEnabled (false, false, nullptr);
        addAndMakeVisible (slider);
        attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (state, paramId, slider);
        slider.onValueChange = [this] { repaint(); };
        slider.setDoubleClickReturnValue (true, (double) state.getParameter (paramId)->convertFrom0to1 (state.getParameter (paramId)->getDefaultValue()));
    }

    void resized() override
    {
        auto r = getLocalBounds();
        r.removeFromTop (14);
        r.removeFromBottom (16);
        slider.setBounds (r);
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Colours::textDim);
        g.setFont (font (10.0f, true, 0.1f));
        g.drawText (name, r.removeFromTop (14.0f), juce::Justification::centred);
        g.setColour (Colours::text);
        g.setFont (font (11.5f));
        const double v = slider.getValue();
        g.drawText (format ? format (v) : juce::String (v, 1), r.removeFromBottom (16.0f), juce::Justification::centred);
    }

    juce::Slider slider;

private:
    juce::String name;
    std::function<juce::String (double)> format;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
};

// Botón on/off enganchado a un parámetro booleano.
class Toggle : public juce::TextButton
{
public:
    Toggle (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, const juce::String& text)
        : juce::TextButton (text)
    {
        setClickingTogglesState (true);
        attachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (state, paramId, *this);
    }

private:
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> attachment;
};
} // namespace orbita::ui
