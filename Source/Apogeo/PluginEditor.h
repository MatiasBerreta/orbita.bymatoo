#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include "PluginProcessor.h"
#include "../Common/OrbitaLookAndFeel.h"
#include "../Common/Widgets.h"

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

    void paint (juce::Graphics&) override;

private:
    float xForFreq (float f) const;
    float yForDb (float db) const;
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
    juce::TextButton resetButton { "RESET" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> targetAttach;

    // 1 · Entrada
    std::unique_ptr<orbita::ui::Knob> gainKnob, subKnob, balanceKnob;
    std::unique_ptr<orbita::ui::Toggle> autoBtn, dcBtn, subBtn, polLBtn, polRBtn;
    juce::ComboBox slopeBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> slopeAttach;
    void paintInputPanel (juce::Graphics&);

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
