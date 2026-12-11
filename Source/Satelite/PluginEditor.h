#pragma once

#include "PluginProcessor.h"
#include "Core/Widgets.h"

namespace satelite::ui
{
using namespace satk::ui;

// LookAndFeel de la suite + fader vertical y slider horizontal propios.
class SatLnf : public satk::ui::LookAndFeel
{
public:
    void drawLinearSlider (juce::Graphics&, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                           juce::Slider::SliderStyle, juce::Slider&) override;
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
} // namespace satelite::ui

//==============================================================================
class SateliteEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit SateliteEditor (SateliteProcessor&);
    ~SateliteEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    void showTab (int t);

private:
    void timerCallback() override;
    void rebuildRows();
    void refreshIdentity();

    SateliteProcessor& proc;
    satelite::ui::SatLnf lnf;

    // encabezado
    juce::TextEditor nameEd;
    juce::ComboBox levelBox, typeBox, groupBox;
    juce::TextButton analyzeBtn { "ANALIZAR" };

    // pestañas
    juce::OwnedArray<juce::TextButton> tabs;
    int currentTab = 0;
    juce::Rectangle<int> bodyArea, stripArea, statusArea;

    // RED
    juce::Viewport netView;
    juce::Component netList;
    juce::OwnedArray<satelite::ui::NetRow> rows;
    std::vector<std::pair<int, juce::uint32>> rowKeys;
    juce::TextButton balanceBtn { "BALANCE AUTOMATICO" }, undoBtn { "DESHACER" };
    satk::ui::Knob strengthKnob;
    juce::Rectangle<int> netArea, netFooter;

    // ENTRADA
    satk::ui::Knob trimKnob;
    satk::ui::Toggle trimAutoBtn, polBtn;
    juce::Rectangle<int> inputArea;

    // tira de canal
    satelite::ui::StereoMeter meter;
    juce::Slider faderSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> faderAtt;
    satk::ui::Toggle muteBtn;

    juce::String status;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SateliteEditor)
};
