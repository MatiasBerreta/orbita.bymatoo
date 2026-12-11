#pragma once

#include "Components.h"

namespace satelite::ui
{
//==============================================================================
// RED: todas las instancias, con fader y mute; balance automático y deshacer.
class RedPage : public Page
{
public:
    explicit RedPage (SateliteProcessor& p);
    void refresh() override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void rebuildRows();
    SateliteProcessor& proc;
    juce::Viewport view;
    juce::Component list;
    juce::OwnedArray<NetRow> rows;
    std::vector<std::pair<int, juce::uint32>> rowKeys;
    juce::TextButton balanceBtn { "BALANCE AUTOMATICO" }, undoBtn { "DESHACER" };
    Knob strengthKnob;
    juce::Rectangle<int> footer;
};

//==============================================================================
// ENTRADA: trim, gain staging automático, polaridad.
class InputPage : public Page
{
public:
    explicit InputPage (SateliteProcessor& p);
    void refresh() override { repaint(); }
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    SateliteProcessor& proc;
    Knob trimKnob;
    Toggle autoBtn, polBtn;
};

//==============================================================================
// LIMPIEZA: HPF, LPF, gate/expansor.
class CleanPage : public Page
{
public:
    explicit CleanPage (SateliteProcessor& p);
    void refresh() override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    SateliteProcessor& proc;
    SpectrumView spectrum;
    Toggle hpfOn, lpfOn, gateOn;
    Knob hpfFreq, lpfFreq, gThr, gRatio, gRange, gAtt, gHold, gRel;
    ChoiceBox hpfSlope, lpfSlope;
    juce::TextButton autoBtn { "AUTO" };
    juce::Rectangle<int> filtArea, gateArea;
};
} // namespace satelite::ui
