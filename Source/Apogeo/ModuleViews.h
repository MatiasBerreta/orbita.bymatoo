#pragma once

// Paneles de cada módulo de la cadena (se muestran de a uno, con pestañas, abajo del editor).
// Coordenadas locales: 1168 x 92.

#include "PluginProcessor.h"
#include "../Common/Widgets.h"

namespace apogeo::views
{
using namespace orbita::ui;

inline juce::String utf (const char* s) { return juce::String::fromUTF8 (s); }

inline juce::String signedDb (double v, int decimals = 1)
{
    if (v <= -99.0) return utf ("\xe2\x80\x94");
    return (v > 0.0 ? "+" : "") + juce::String (v, decimals);
}

// filas "etiqueta ........ valor" del bloque de lecturas de la izquierda
struct Readout
{
    juce::Graphics& g;
    juce::Rectangle<float> r { 16.0f, 0.0f, 264.0f, 92.0f };

    void line (const juce::String& label, const juce::String& value, juce::Colour c = Colours::text)
    {
        auto l = r.removeFromTop (23.0f);
        g.setColour (Colours::textDim);
        g.setFont (font (10.5f, true, 0.08f));
        g.drawText (label, l, juce::Justification::centredLeft);
        g.setColour (c);
        g.setFont (font (13.0f));
        g.drawText (value, l, juce::Justification::centredRight);
    }
};

class ModuleView : public juce::Component
{
public:
    virtual void tick() { repaint(); }
};

//==============================================================================
class InputView : public ModuleView
{
public:
    explicit InputView (ApogeoProcessor& p) : proc (p)
    {
        auto dbFmt = [] (double v) { return signedDb (v) + " dB"; };
        gain = std::make_unique<Knob> (proc.apvts, "in_gain", "GANANCIA", dbFmt);
        sub = std::make_unique<Knob> (proc.apvts, "sub_freq", utf ("SUBS\xc3\x93NICO"), [] (double v) { return juce::String (v, 1) + " Hz"; });
        bal = std::make_unique<Knob> (proc.apvts, "balance", "BALANCE L/R", [] (double v)
        {
            const int pc = (int) std::lround (v);
            return pc == 0 ? juce::String ("CENTRO") : (pc < 0 ? "L " + juce::String (-pc) + "%" : "R " + juce::String (pc) + "%");
        });
        autoBtn = std::make_unique<Toggle> (proc.apvts, "in_auto", "AUTO GAIN");
        dcBtn = std::make_unique<Toggle> (proc.apvts, "dc_on", "QUITAR DC");
        subBtn = std::make_unique<Toggle> (proc.apvts, "sub_on", utf ("FILTRO SUBS\xc3\x93NICO"));
        polL = std::make_unique<Toggle> (proc.apvts, "pol_l", utf ("\xc3\x98 INVERTIR L"));
        polR = std::make_unique<Toggle> (proc.apvts, "pol_r", utf ("\xc3\x98 INVERTIR R"));
        autoBtn->setTooltip (utf ("Lleva la entrada a -18 LUFS integrados (true peak \xe2\x89\xa4 -3 dBTP). Reproduc\xc3\xad el tema unos segundos."));
        slope.addItemList ({ "12 dB/oct", "24 dB/oct", "48 dB/oct" }, 1);
        slopeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "sub_slope", slope);

        for (juce::Component* c : std::initializer_list<juce::Component*> { gain.get(), sub.get(), bal.get(), autoBtn.get(), dcBtn.get(),
                                                                            subBtn.get(), polL.get(), polR.get(), &slope })
            addAndMakeVisible (c);
    }

    void resized() override
    {
        gain->setBounds (300, 0, 84, 92);
        autoBtn->setBounds (396, 12, 120, 28);
        dcBtn->setBounds (396, 52, 120, 28);
        subBtn->setBounds (532, 12, 150, 28);
        slope.setBounds (532, 52, 150, 28);
        sub->setBounds (696, 0, 84, 92);
        bal->setBounds (792, 0, 92, 92);
        polL->setBounds (900, 12, 110, 28);
        polR->setBounds (900, 52, 110, 28);
    }

    void paint (juce::Graphics& g) override
    {
        const float integ = proc.inLoudness.integrated.load(), st = proc.inLoudness.shortTerm.load();
        const float tp = proc.inTruePeak.truePeakDb();
        Readout r { g };
        r.line ("ENTRADA INTEGRADO", signedDb (integ) + " LUFS");
        r.line ("ENTRADA CORTO PLAZO", signedDb (st) + " LUFS");
        r.line ("ENTRADA TRUE PEAK", signedDb (tp) + " dBTP", tp > -0.1f ? Colours::danger : Colours::text);
        const bool autoOn = proc.apvts.getRawParameterValue ("in_auto")->load() > 0.5f;
        r.line ("AUTO GAIN",
                autoOn ? (integ > -70.0f ? utf ("ajustando \xe2\x86\x92 ") + signedDb (proc.autoGainDb.load()) + " dB" : utf ("midiendo\xe2\x80\xa6"))
                       : juce::String ("apagado"),
                autoOn ? Colours::accent : Colours::textDim);

        g.setColour (Colours::textDim);
        g.setFont (font (10.0f, false));
        g.drawFittedText (utf ("Prepara la se\xc3\xb1" "al: nivel, DC, subgraves in\xc3\xbatiles, polaridad y balance."),
                          juce::Rectangle<int> (1028, 8, 128, 80), juce::Justification::topLeft, 6);
    }

private:
    ApogeoProcessor& proc;
    std::unique_ptr<Knob> gain, sub, bal;
    std::unique_ptr<Toggle> autoBtn, dcBtn, subBtn, polL, polR;
    juce::ComboBox slope;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> slopeAttach;
};

//==============================================================================
class LoudnessView : public ModuleView
{
public:
    explicit LoudnessView (ApogeoProcessor& p) : proc (p)
    {
        drive = std::make_unique<Knob> (proc.apvts, "drive", "EMPUJE", [] (double v) { return signedDb (v) + " dB"; });
        clipThr = std::make_unique<Knob> (proc.apvts, "clip_thr", "UMBRAL CLIP", [] (double v) { return signedDb (v) + " dB"; });
        ceiling = std::make_unique<Knob> (proc.apvts, "ceiling", "TECHO", [] (double v) { return juce::String (v, 1) + " dBTP"; });
        release = std::make_unique<Knob> (proc.apvts, "release", "RELEASE", [] (double v) { return juce::String ((int) std::lround (v)) + " ms"; });
        limBtn = std::make_unique<Toggle> (proc.apvts, "loud_on", "LIMITADOR");
        autoBtn = std::make_unique<Toggle> (proc.apvts, "loud_auto", "AUTO LOUDNESS");
        clipBtn = std::make_unique<Toggle> (proc.apvts, "clip_on", "CLIPPER");
        autoBtn->setTooltip (utf ("Sube o baja el EMPUJE para que los drops lleguen al objetivo. Si el limitador ya reduce m\xc3\xa1s de 6 dB, deja de subir para no aplastar el kick."));
        clipMode.addItemList ({ "Clip suave", "Clip duro" }, 1);
        clipAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "clip_mode", clipMode);

        for (juce::Component* c : std::initializer_list<juce::Component*> { drive.get(), clipThr.get(), ceiling.get(), release.get(),
                                                                            limBtn.get(), autoBtn.get(), clipBtn.get(), &clipMode })
            addAndMakeVisible (c);
    }

    void tick() override
    {
        grBar = juce::jmax (proc.grForUi.exchange (0.0f), grBar - 0.4f);
        repaint();
    }

    void resized() override
    {
        drive->setBounds (300, 0, 84, 92);
        limBtn->setBounds (396, 12, 120, 28);
        autoBtn->setBounds (396, 52, 120, 28);
        clipBtn->setBounds (532, 12, 120, 28);
        clipMode.setBounds (532, 52, 120, 28);
        clipThr->setBounds (664, 0, 84, 92);
        ceiling->setBounds (756, 0, 84, 92);
        release->setBounds (848, 0, 84, 92);
    }

    void paint (juce::Graphics& g) override
    {
        const float st = proc.loudness.shortTerm.load(), target = proc.getTargetLufs();
        const float gr = proc.grRecentDb.load();
        Readout r { g };
        r.line ("SALIDA CORTO PLAZO", signedDb (st) + " LUFS");
        r.line ("OBJETIVO", juce::String (target, 1) + " LUFS");
        r.line (utf ("REDUCCI\xc3\x93N (3 s)"), gr > 0.05f ? "-" + juce::String (gr, 1) + " dB" : juce::String ("0.0 dB"),
                gr > 6.0f ? Colours::danger : (gr > 3.0f ? Colours::warn : Colours::text));

        static const char* states[] { "apagado", "midiendo\xe2\x80\xa6", "ajustando el empuje", "en el objetivo", "frenado: protege el kick" };
        const int s = juce::jlimit (0, 4, proc.loudAutoState.load());
        r.line ("AUTO LOUDNESS", utf (states[s]),
                s == 0 ? Colours::textDim : (s == 4 ? Colours::warn : (s == 3 ? Colours::good : Colours::accent)));

        // medidor de reducción (0 a 12 dB)
        auto m = juce::Rectangle<float> (948.0f, 6.0f, 208.0f, 80.0f);
        g.setColour (Colours::textDim);
        g.setFont (font (10.0f, true, 0.1f));
        g.drawText (utf ("REDUCCI\xc3\x93N DEL LIMITADOR"), m.removeFromTop (14.0f), juce::Justification::centredLeft);
        auto bar = m.removeFromTop (16.0f).withTrimmedTop (2.0f);
        g.setColour (Colours::panelHi);
        g.fillRoundedRectangle (bar, 3.0f);
        const float w = bar.getWidth() * juce::jlimit (0.0f, 1.0f, grBar / 12.0f);
        g.setColour (grBar > 6.0f ? Colours::danger : (grBar > 3.0f ? Colours::warn : Colours::accent));
        g.fillRoundedRectangle (bar.withWidth (w), 3.0f);
        g.setColour (Colours::textDim);
        g.setFont (font (9.0f, false));
        auto scale = m.removeFromTop (12.0f);
        for (int db : { 0, 3, 6, 9, 12 })
            g.drawText (juce::String (db), juce::Rectangle<float> (scale.getX() + scale.getWidth() * (float) db / 12.0f - 10.0f, scale.getY(), 20.0f, 12.0f),
                        juce::Justification::centred);

        const double ms = 1000.0 * proc.latencySamples.load() / juce::jmax (1.0, proc.currentSampleRate.load());
        g.setFont (font (10.0f, false));
        g.drawText (utf ("Oversampling \xc3\x97" "4 \xc2\xb7 latencia ") + juce::String (ms, 1) + " ms",
                    m.removeFromTop (18.0f).withTrimmedTop (4.0f), juce::Justification::centredLeft);
    }

private:
    ApogeoProcessor& proc;
    std::unique_ptr<Knob> drive, clipThr, ceiling, release;
    std::unique_ptr<Toggle> limBtn, autoBtn, clipBtn;
    juce::ComboBox clipMode;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> clipAttach;
    float grBar = 0.0f;
};
} // namespace apogeo::views
