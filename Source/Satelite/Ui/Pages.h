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
//==============================================================================
// EQ: 4 bandas (M/S, dinámicas), anti-choque entre instancias y supresor de resonancias.
class EqPage : public Page
{
public:
    explicit EqPage (SateliteProcessor& p);
    void refresh() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void selectBand (int b);

private:
    struct Handles : public juce::Component
    {
        explicit Handles (EqPage& o) : owner (o) {}
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
        juce::Point<float> posOf (int b) const;
        EqPage& owner;
        int dragging = -1;
    };

    SateliteProcessor& proc;
    SpectrumView spectrum;
    Handles handles { *this };
    Toggle eqOn, unmaskOn, resOn;
    juce::OwnedArray<juce::TextButton> bandBtns;
    int band = 0;
    std::unique_ptr<Toggle> bOn, bDyn;
    std::unique_ptr<Knob> bFreq, bGain, bQ, bThr;
    std::unique_ptr<ChoiceBox> bShape, bMs;
    Knob unmaskAmt, resDepth, resSens, resLo, resHi;
    juce::TextButton autoBtn { "AUTO" };
    juce::Rectangle<int> bandArea, unmaskArea, resArea;
};

//==============================================================================
// DINÁMICA: compresor (paralela NY), transient shaper, multibanda y clipper.
class DynPage : public Page
{
public:
    explicit DynPage (SateliteProcessor& p);
    void refresh() override { repaint(); }
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    SateliteProcessor& proc;
    Toggle compOn, autoRel, tsOn, mbOn, clipOn, clipSoft;
    Knob cThr, cRatio, cAtt, cRel, cKnee, cMakeup, cMix, tsAtt, tsSus, mbF1, mbF2, mbAtt, mbRel, clThr;
    juce::OwnedArray<Toggle> mbBandOn;
    juce::OwnedArray<Knob> mbKnobs;
    juce::TextButton autoBtn { "AUTO" };
    juce::Rectangle<int> compArea, tsArea, clipArea, mbArea, compMeter, clipMeter;
    std::array<juce::Rectangle<int>, 3> mbMeters;
};

//==============================================================================
// GRAVES: ducking (sidechain / groove del kick / voz), fase kick-bajo, mono, tonalidad.
class LowPage : public Page
{
public:
    explicit LowPage (SateliteProcessor& p);
    void refresh() override { repaint(); }
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    SateliteProcessor& proc;
    Toggle duckOn, duckLow, monoOn, polBtn;
    ChoiceBox duckSrc;
    Knob depth, att, hold, rel, freq, monoFreq, phaseDelay;
    juce::TextButton autoBtn { "AUTO" };
    juce::Rectangle<int> duckArea, phaseArea, monoArea, keyArea, duckInfo, phaseInfo;
};
} // namespace satelite::ui
