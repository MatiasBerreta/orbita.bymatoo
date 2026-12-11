#pragma once

// Componentes de la interfaz de SATELITE.

#include "../PluginProcessor.h"
#include "../Core/Widgets.h"

namespace satelite::ui
{
using namespace satk::ui;
namespace C = satk::ui::Colours;

inline juce::String fmtDb (double v) { return v <= -47.95 ? juce::String ("-inf") : (v > 0 ? "+" : "") + juce::String (v, 1) + " dB"; }
inline juce::String fmtLufs (float v) { return v <= -69.9f ? juce::String ("--") : juce::String (v, 1); }
inline juce::String fmtHz (double v) { return v >= 1000.0 ? juce::String (v / 1000.0, 2) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz"; }

inline juce::Colour levelColour (float db)
{
    if (db > -0.5f) return C::danger;
    if (db > -6.0f) return C::warn;
    return C::good;
}

//==============================================================================
class SatLnf : public satk::ui::LookAndFeel
{
public:
    void drawLinearSlider (juce::Graphics&, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                           juce::Slider::SliderStyle, juce::Slider&) override;
};

// Página de un módulo. refresh() se llama 30 veces por segundo.
class Page : public juce::Component
{
public:
    virtual void refresh() {}
};

// ComboBox enganchado a un parámetro de elección
class ChoiceBox : public juce::ComboBox
{
public:
    ChoiceBox (juce::AudioProcessorValueTreeState& s, const juce::String& id)
    {
        if (auto* p = dynamic_cast<juce::AudioParameterChoice*> (s.getParameter (id)))
            addItemList (p->choices, 1);
        att = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (s, id, *this);
    }

private:
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> att;
};

// Medidor estéreo vertical (salida) con pico retenido y aviso de clip.
class StereoMeter : public juce::Component
{
public:
    explicit StereoMeter (SateliteProcessor& p) : proc (p) {}
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override { proc.outClip = 0.0f; }
    static float dbToY (float db, juce::Rectangle<float> r);

private:
    SateliteProcessor& proc;
};

// Una fila de la Red: color, nombre, tipo, medidor, fader y mute de cualquier instancia.
class NetRow : public juce::Component
{
public:
    NetRow (SateliteProcessor& p, int slot);
    void refresh();
    void paint (juce::Graphics&) override;
    void resized() override;
    int slot;

private:
    SateliteProcessor& proc;
    juce::Slider fader;
    juce::TextButton muteBtn { "M" };
    float meterDb = -100.0f, lufs = -100.0f;
    juce::String name, sub;
    juce::Colour colour;
};

// Espectro de entrada (en vivo y promedio) con la curva de respuesta del módulo encima.
class SpectrumView : public juce::Component
{
public:
    explicit SpectrumView (SateliteProcessor& p) : proc (p) {}
    std::function<double (double hz)> response;     // magnitud lineal; vacío = no se dibuja
    std::function<void (juce::Graphics&, SpectrumView&)> overlay;
    void paint (juce::Graphics&) override;

    float xForHz (double hz) const;
    double hzForX (float x) const;
    float yForDb (float db) const;          // espectro (con inclinación de 4,5 dB/oct)
    float yForGain (float db) const;        // respuesta (±24 dB)

private:
    SateliteProcessor& proc;
};

// Fila de perillas con título de sección
struct KnobRow
{
    static void layout (juce::Rectangle<int> r, std::initializer_list<juce::Component*> items, int w = 78)
    {
        for (auto* c : items)
        {
            c->setBounds (r.removeFromLeft (w));
            r.removeFromLeft (6);
        }
    }
};
} // namespace satelite::ui
