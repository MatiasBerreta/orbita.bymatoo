#pragma once

// Piezas comunes de los módulos de SATELITE: helpers de parámetros y contexto del modo automático.

#include <juce_audio_processors/juce_audio_processors.h>
#include <vector>
#include <array>
#include "../Roles.h"
#include "../Dsp/Analyzer.h"

namespace satelite
{
using Layout = juce::AudioProcessorValueTreeState::ParameterLayout;
using Changes = std::vector<std::pair<juce::String, float>>;

namespace params
{
inline juce::String fmt (float v, int dec, const char* unit)
{
    return juce::String (v, dec) + (unit[0] ? juce::String (" ") + unit : juce::String());
}

inline void addFloat (Layout& l, const char* id, const char* name, float lo, float hi, float def, const char* unit,
                      float skewCentre = 0.0f, int decimals = 1)
{
    juce::NormalisableRange<float> r (lo, hi, 0.0f);
    if (skewCentre > lo && skewCentre < hi) r.setSkewForCentre (skewCentre);
    const juce::String u (unit);
    l.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { id, 1 }, name, r, def,
        juce::AudioParameterFloatAttributes().withLabel (u).withStringFromValueFunction (
            [u, decimals] (float v, int) { return v >= 1000.0f && u == "Hz" ? juce::String (v / 1000.0f, 2) + " kHz"
                                                                           : juce::String (v, decimals) + (u.isNotEmpty() ? " " + u : juce::String()); })));
}

inline void addBool (Layout& l, const char* id, const char* name, bool def)
{
    l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id, 1 }, name, def));
}

inline void addChoice (Layout& l, const char* id, const char* name, juce::StringArray choices, int def)
{
    l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id, 1 }, name, choices, def));
}
} // namespace params

// Lectura rápida de un parámetro desde el hilo de audio
struct PRef
{
    std::atomic<float>* p = nullptr;
    void attach (juce::AudioProcessorValueTreeState& s, const char* id) { p = s.getRawParameterValue (id); jassert (p != nullptr); }
    float operator()() const { return p->load(); }
    bool on() const { return p->load() > 0.5f; }
    int index() const { return (int) std::lround (p->load()); }
};

// Fundido de 1 bloque al prender o apagar un proceso (evita clicks)
struct Crossfade
{
    std::array<std::vector<float>, 2> dry;
    void prepare (int maxBlock) { for (auto& d : dry) d.assign ((size_t) juce::jmax (1, maxBlock), 0.0f); }
    bool fits (int n) const { return n <= (int) dry[0].size(); }
    void store (const float* const* x, int numCh, int n)
    {
        for (int c = 0; c < numCh && c < 2; ++c) std::copy (x[c], x[c] + n, dry[(size_t) c].begin());
    }
    // fadeIn: de seco a procesado. Si no, de procesado a seco.
    void blend (float* const* x, int numCh, int n, bool fadeIn)
    {
        for (int c = 0; c < numCh && c < 2; ++c)
            for (int i = 0; i < n; ++i)
            {
                const float a = (float) (i + 1) / (float) n, w = fadeIn ? a : 1.0f - a;
                x[c][i] = dry[(size_t) c][(size_t) i] + w * (x[c][i] - dry[(size_t) c][(size_t) i]);
            }
    }
};

// Lo que el modo automático sabe de esta instancia
struct AutoContext
{
    int type = kOtro, level = kCanal, group = kNinguno;
    double sampleRate = 48000.0, bpm = 0.0;
    const dsp::Analyzer* analyzer = nullptr;   // espectro de entrada (después del trim)
    float activeLufs = -100.0f, peakDb = -100.0f, trimDb = 0.0f;   // peakDb: pico de entrada antes del trim
    float noiseP10 = -200.0f, levelP90 = -200.0f;   // niveles de 10 ms (ya corregidos por levelOffset)
    float levelOffset = 0.0f;   // cambio de trim desde que se midió: sumar a niveles del analizador
    juce::AudioProcessorValueTreeState* state = nullptr;

    bool hasSpectrum() const { return analyzer != nullptr && analyzer->numFrames() > 20; }
    bool isLowEnd() const { return kTypes[(size_t) juce::jlimit (0, kNumTypes - 1, type)].lowEnd; }
};
} // namespace satelite
