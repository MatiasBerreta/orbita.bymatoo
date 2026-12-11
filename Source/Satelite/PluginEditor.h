#pragma once

#include "PluginProcessor.h"
#include "Ui/Components.h"
#include "Ui/Pages.h"

//==============================================================================
class SateliteEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit SateliteEditor (SateliteProcessor&);
    ~SateliteEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    void showTab (int t);
    int getNumTabs() const { return pages.size(); }

private:
    void timerCallback() override;
    void refreshIdentity();

    SateliteProcessor& proc;
    satelite::ui::SatLnf lnf;

    // encabezado
    juce::TextEditor nameEd;
    juce::ComboBox levelBox, typeBox, groupBox;
    juce::TextButton analyzeBtn { "ANALIZAR" };
    juce::TextButton peakBtn { "PICOS A -6" };
    juce::Rectangle<int> masterArea;
    juce::String masterText;

    // pestañas
    juce::OwnedArray<juce::TextButton> tabs;
    juce::OwnedArray<satelite::ui::Page> pages;
    int currentTab = 0;
    juce::Rectangle<int> stripArea, statusArea;

    // tira de canal
    satelite::ui::StereoMeter meter;
    juce::Slider faderSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> faderAtt;
    satk::ui::Toggle muteBtn;

    juce::String status;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SateliteEditor)
};
