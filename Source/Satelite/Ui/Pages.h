#pragma once

#include "Components.h"
#include "../../Common/Copiloto/ChatView.h"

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
    juce::Rectangle<int> footer, askArea;
    juce::TextEditor askBox;
    juce::TextButton askBtn { "HACER" };
    juce::String askReply;
    void ask();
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
// COLOR: de-esser (antes del compresor) y saturación cinta / válvula / transistor.
class ColorPage : public Page
{
public:
    explicit ColorPage (SateliteProcessor& p);
    void refresh() override { repaint(); }
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    SateliteProcessor& proc;
    Toggle dsOn, satOn, satComp;
    ChoiceBox satMode;
    Knob dsFreq, dsThr, dsRange, satDrive, satMix, satTone;
    juce::TextButton autoBtn { "AUTO" };
    juce::Rectangle<int> dsArea, satArea, dsMeter, satMeter;
};

//==============================================================================
// ESTÉREO: paneo, ancho M/S y correlación de entrada y salida.
class StereoPage : public Page
{
public:
    explicit StereoPage (SateliteProcessor& p);
    void refresh() override { repaint(); }
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    SateliteProcessor& proc;
    Knob pan, width;
    juce::TextButton autoBtn { "AUTO" }, centreBtn { "CENTRO" };
    juce::Rectangle<int> knobArea, corrInArea, corrOutArea, infoArea;
};

//==============================================================================
// ESPACIO: reverb y delay internos (BPM), pre-delay, EQ del retorno y ducking de colas.
class SpacePage : public Page
{
public:
    explicit SpacePage (SateliteProcessor& p);
    void refresh() override { repaint(); }
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    SateliteProcessor& proc;
    Toggle rvOn, dlOn, dlPp;
    ChoiceBox preSync, dlTime;
    Knob rvSend, rvDecay, rvSize, rvDamp, rvPre, rvHp, rvLp, rvDuck, rvWidth, dlSend, dlFb, dlHp, dlLp, dlDuck;
    juce::TextButton autoBtn { "AUTO" };
    juce::Rectangle<int> rvArea, dlArea, rvInfo, dlInfo, duckMeter;
};

//==============================================================================
// MEZCLA: rider de volumen, secciones (drop / break), salida (headroom), A/B igualado y referencia.
class MixPage : public Page
{
public:
    explicit MixPage (SateliteProcessor& p);
    void refresh() override { repaint(); }
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    SateliteProcessor& proc;
    Toggle rdOn, secOn, abBtn, refOn;
    Knob rdTarget, rdRange, rdSpeed, secDrop, secBreak, secSpace, outGain;
    juce::TextButton autoBtn { "AUTO" }, matchBtn { "IGUALAR TONO" };
    juce::Rectangle<int> rdArea, secArea, outArea, refArea, rdMeter, secInfo, abInfo, refGraph;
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

//==============================================================================
// COPILOTO (opcional): chat con Claude que ve toda la Red. Se crea recién al abrir la pestaña.
class CopilotoPage : public Page
{
public:
    explicit CopilotoPage (SateliteProcessor& p) : proc (p) {}

    void visibilityChanged() override
    {
        if (! isVisible() || chat != nullptr) return;
        const orbita::copiloto::Palette pal { C::bg, C::panel, C::panelHi, C::stroke, C::text, C::textDim, C::accent, C::warn, C::danger };
        juce::StringArray examples;
        examples.add (juce::String::fromUTF8 ("que el bajo protagonice en el drop"));
        examples.add (juce::String::fromUTF8 ("voz m\xc3\xa1s al frente"));
        examples.add (juce::String::fromUTF8 ("baj\xc3\xa1 un poco los hats y abr\xc3\xad los pads"));
        examples.add (juce::String::fromUTF8 ("el kick y el bajo chocan, arreglalo"));
        examples.add (juce::String::fromUTF8 ("\xc2\xbf" "qu\xc3\xa9 pista est\xc3\xa1 demasiado fuerte?"));
        chat = std::make_unique<orbita::copiloto::ChatView> (proc.getCopiloto(), pal, examples);
        addAndMakeVisible (*chat);
        resized();
    }

    void resized() override { if (chat != nullptr) chat->setBounds (getLocalBounds()); }

private:
    SateliteProcessor& proc;
    std::unique_ptr<orbita::copiloto::ChatView> chat;
};
} // namespace satelite::ui
