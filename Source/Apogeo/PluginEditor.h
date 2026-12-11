#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include "PluginProcessor.h"
#include "../Common/OrbitaLookAndFeel.h"
#include "ModuleViews.h"
#include "../Common/Copiloto/ChatView.h"

namespace apogeo
{
constexpr int kFftOrder = 12;
constexpr int kFftSize = 1 << kFftOrder;
constexpr int kSpecPoints = 240;
constexpr int kScopeRing = 8192;
constexpr int kHistory = 600;   // 60 s a 10 Hz

struct ScopeData
{
    std::array<float, kScopeRing> l {}, r {};
    int write = 0;   // próxima posición a escribir
};

//==============================================================================
class SpectrumView : public juce::Component
{
public:
    std::array<float, kSpecPoints> live {}, average {};   // dB (con inclinación aplicada)
    std::array<float, kSpecPoints + 1> freqs {};
    bool hasData = false;

    // curva de EQ superpuesta, con un punto arrastrable por banda
    struct Node { float freq = 1000.0f, gain = 0.0f; bool on = false; };
    std::array<float, kSpecPoints> eqCurve {};
    std::array<Node, 6> nodes {};
    int selectedNode = 0;
    std::function<void (int)> onSelect, onDragStart, onDragEnd;
    std::function<void (int, float, float)> onDrag;   // banda, frecuencia, ganancia

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    float xForFreq (float f) const;
    float freqForX (float x) const;
    float yForDb (float db) const;
    float yForEq (float g) const;
    float eqForY (float y) const;
    void drawEq (juce::Graphics&);
    int dragging = -1;
};

//==============================================================================
class Goniometer : public juce::Component
{
public:
    explicit Goniometer (const ScopeData& d) : data (d) {}
    float correlation = 1.0f;
    void paint (juce::Graphics&) override;

private:
    const ScopeData& data;
    float autoGain = 1.0f;
};

//==============================================================================
class LoudnessHistory : public juce::Component
{
public:
    std::array<float, kHistory> shortTerm {}, momentary {};
    int write = 0;
    float target = -7.0f;
    void push (float st, float m);
    void clear();
    void paint (juce::Graphics&) override;
};
} // namespace apogeo

//==============================================================================
class ApogeoEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit ApogeoEditor (ApogeoProcessor&);
    ~ApogeoEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void updateSpectrum();
    void paintReadouts (juce::Graphics&, juce::Rectangle<float>);

    ApogeoProcessor& proc;
    orbita::ui::LookAndFeel lnf;

    juce::ComboBox targetBox;
    juce::TextButton resetButton { "RESET" }, undoButton { "DESHACER" }, redoButton { "REHACER" };

    // COPILOTO: chat con Claude, ocupa el lugar del espectro, el estéreo y el historial
    juce::TextButton copilotoButton { "COPILOTO" };
    std::unique_ptr<orbita::copiloto::ChatView> chat;
public:
    void showCopiloto (bool open);
private:
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> targetAttach;

    // módulos de la cadena, con pestañas
    static constexpr int kNumModules = 10;
    std::array<std::unique_ptr<apogeo::views::ModuleView>, kNumModules> moduleViews;
    std::array<juce::TextButton, kNumModules> moduleTabs;
    int currentModule = 0;
    void showModule (int index);

    apogeo::ScopeData scope;
    apogeo::SpectrumView spectrum;
    apogeo::Goniometer gonio { scope };
    apogeo::LoudnessHistory history;

    juce::dsp::FFT fft { apogeo::kFftOrder };
    std::array<float, apogeo::kFftSize> window {};
    std::array<float, apogeo::kFftSize * 2> fftData {};
    std::array<double, apogeo::kSpecPoints> avgPower {};
    int avgCount = 0;

    std::vector<float> popL, popR;
    std::array<float, 2> peakBar { 0.0f, 0.0f }, peakHold { 0.0f, 0.0f };
    std::array<int, 2> holdTicks { 0, 0 };
    int tick = 0;

    juce::Rectangle<int> readoutArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ApogeoEditor)
};
