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
                gr > ApogeoProcessor::kLimiterMaxDb ? Colours::danger : (gr > ApogeoProcessor::kLimiterSoftDb ? Colours::warn : Colours::text));

        static const char* states[] { "apagado", "midiendo\xe2\x80\xa6", "ajustando el empuje", "en el objetivo", "frenado: limpio antes que fuerte" };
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

//==============================================================================
class EqView : public ModuleView
{
public:
    explicit EqView (ApogeoProcessor& p) : proc (p)
    {
        const char* names[] { "GRAVES", "BANDA 2", "BANDA 3", "BANDA 4", "BANDA 5", "AIRE" };
        for (int i = 0; i < orbita::EqEngine::kBands; ++i)
        {
            auto& b = bandBtns[(size_t) i];
            b.setButtonText (names[i]);
            b.setClickingTogglesState (true);
            b.setRadioGroupId (4301);
            b.onClick = [this, i] { if (bandBtns[(size_t) i].getToggleState()) select (i); };
            addAndMakeVisible (b);
        }
        eqOn = std::make_unique<Toggle> (proc.apvts, "eq_on", "EQ ACTIVA");
        addAndMakeVisible (*eqOn);
        phase.addItemList (juce::StringArray { utf ("Fase m\xc3\xadnima"), juce::String ("Fase lineal") }, 1);
        phaseAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "eq_phase", phase);
        phase.setTooltip (utf ("Fase lineal: sin corrimiento de fase, m\xc3\xa1s latencia (~85 ms). Las bandas din\xc3\xa1micas siempre son de fase m\xc3\xadnima."));
        addAndMakeVisible (phase);
        mode.addItemList ({ "Stereo", "Mid", "Side" }, 1);
        addAndMakeVisible (mode);
        select (0);
    }

    std::function<void (int)> onSelect;
    int getSelected() const { return selected; }

    void select (int b)
    {
        selected = juce::jlimit (0, orbita::EqEngine::kBands - 1, b);
        bandBtns[(size_t) selected].setToggleState (true, juce::dontSendNotification);
        auto id = [this] (const char* n) { return ApogeoProcessor::bandParam (selected, n); };

        onBtn = std::make_unique<Toggle> (proc.apvts, id ("on"), "ON");
        dynBtn = std::make_unique<Toggle> (proc.apvts, id ("dyn"), utf ("DIN\xc3\x81MICA"));
        dynBtn->setTooltip (utf ("La banda act\xc3\xba" "a solo cuando su nivel supera el UMBRAL (corta solo cuando aparece el problema)."));
        freq = std::make_unique<Knob> (proc.apvts, id ("freq"), "FRECUENCIA", [] (double v)
        {
            return v >= 1000.0 ? juce::String (v / 1000.0, 2) + " kHz" : juce::String ((int) std::lround (v)) + " Hz";
        });
        gain = std::make_unique<Knob> (proc.apvts, id ("gain"), "GANANCIA", [] (double v) { return signedDb (v) + " dB"; });
        q = std::make_unique<Knob> (proc.apvts, id ("q"), "Q", [] (double v) { return juce::String (v, 2); });
        thr = std::make_unique<Knob> (proc.apvts, id ("thr"), "UMBRAL", [] (double v) { return juce::String (v, 1) + " dB"; });
        modeAttach.reset();
        modeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, id ("mode"), mode);

        for (juce::Component* c : std::initializer_list<juce::Component*> { onBtn.get(), dynBtn.get(), freq.get(), gain.get(), q.get(), thr.get() })
            addAndMakeVisible (c);
        resized();
        repaint();
        if (onSelect) onSelect (selected);
    }

    void resized() override
    {
        for (int i = 0; i < orbita::EqEngine::kBands; ++i)
            bandBtns[(size_t) i].setBounds (292 + (i % 3) * 64, 12 + (i / 3) * 40, 60, 28);
        if (onBtn == nullptr) return;
        onBtn->setBounds (496, 12, 80, 28);
        mode.setBounds (496, 52, 80, 28);
        freq->setBounds (586, 0, 74, 92);
        gain->setBounds (662, 0, 74, 92);
        q->setBounds (738, 0, 64, 92);
        dynBtn->setBounds (810, 12, 96, 28);
        thr->setBounds (910, 0, 74, 92);
        eqOn->setBounds (994, 12, 162, 28);
        phase.setBounds (994, 52, 162, 28);
    }

    void paint (juce::Graphics& g) override
    {
        const bool lin = proc.apvts.getRawParameterValue ("eq_phase")->load() > 0.5f;
        const double ms = 1000.0 * proc.latencySamples.load() / juce::jmax (1.0, proc.currentSampleRate.load());
        std::array<orbita::BandSettings, orbita::EqEngine::kBands> bands;
        proc.readBands (bands);
        const auto& b = bands[(size_t) selected];

        Readout r { g };
        r.line ("FASE", lin ? "Lineal" : utf ("M\xc3\xadnima"));
        r.line ("LATENCIA TOTAL", juce::String (ms, 1) + " ms");
        int active = 0;
        for (const auto& x : bands) active += x.on ? 1 : 0;
        r.line ("BANDAS ACTIVAS", juce::String (active) + " de 6");
        if (b.dynamic && b.on)
            r.line (utf ("DIN\xc3\x81MICA AHORA"), signedDb (proc.eq.getDynamicGain (selected)) + " dB", Colours::accent);
        else
            r.line ("BANDA ELEGIDA", b.on ? signedDb (b.gainDb) + " dB" : juce::String ("apagada"), b.on ? Colours::text : Colours::textDim);

        g.setColour (Colours::textDim);
        g.setFont (font (9.5f, false));
        g.drawText (utf ("Arrastr\xc3\xa1 los puntos sobre el espectro"), juce::Rectangle<int> (292, 80, 200, 12), juce::Justification::centredLeft);
    }

private:
    ApogeoProcessor& proc;
    std::array<juce::TextButton, orbita::EqEngine::kBands> bandBtns;
    std::unique_ptr<Toggle> eqOn, onBtn, dynBtn;
    std::unique_ptr<Knob> freq, gain, q, thr;
    juce::ComboBox phase, mode;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> phaseAttach, modeAttach;
    int selected = 0;
};

//==============================================================================
class SuppressorView : public ModuleView
{
public:
    explicit SuppressorView (ApogeoProcessor& p) : proc (p)
    {
        onBtn = std::make_unique<Toggle> (proc.apvts, "res_on", "SUPRESOR");
        depth = std::make_unique<Knob> (proc.apvts, "res_depth", "PROFUNDIDAD", [] (double v) { return juce::String (v, 1) + " dB"; });
        thr = std::make_unique<Knob> (proc.apvts, "res_thr", "UMBRAL", [] (double v) { return juce::String (v, 1) + " dB"; });
        onBtn->setTooltip (utf ("Aten\xc3\xba" "a solo las resonancias angostas que sobresalen (estilo soothe), entre 180 Hz y 18 kHz."));
        for (juce::Component* c : std::initializer_list<juce::Component*> { onBtn.get(), depth.get(), thr.get() })
            addAndMakeVisible (c);
    }

    void resized() override
    {
        onBtn->setBounds (300, 12, 120, 28);
        depth->setBounds (432, 0, 84, 92);
        thr->setBounds (524, 0, 84, 92);
    }

    void paint (juce::Graphics& g) override
    {
        auto& s = proc.suppressor;
        const bool on = proc.apvts.getRawParameterValue ("res_on")->load() > 0.5f;
        const float mc = s.maxCutDb.load(), mf = s.maxCutHz.load();
        Readout r { g };
        r.line ("ESTADO", on ? "activo" : "apagado", on ? Colours::accent : Colours::textDim);
        r.line (utf ("RECORTE M\xc3\x81XIMO"), on && mc > 0.05f ? "-" + juce::String (mc, 1) + " dB" : juce::String ("0.0 dB"));
        r.line ("EN", on && mc > 0.05f ? (mf >= 1000.0f ? juce::String (mf / 1000.0f, 2) + " kHz" : juce::String ((int) mf) + " Hz")
                                       : utf ("\xe2\x80\x94"));
        r.line ("VENTANA FFT", juce::String (s.getFftSize()) + " muestras");

        // recorte por frecuencia
        auto area = juce::Rectangle<float> (624.0f, 6.0f, 532.0f, 80.0f);
        g.setColour (Colours::panelHi);
        g.fillRoundedRectangle (area, 6.0f);
        g.setColour (Colours::textDim);
        g.setFont (font (9.0f, false));
        auto xFor = [&] (double f) { return area.getX() + area.getWidth() * (float) (std::log (f / 100.0) / std::log (200.0)); };
        for (double f : { 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
            g.drawText (f >= 1000.0 ? juce::String ((int) (f / 1000.0)) + "k" : juce::String ((int) f),
                        juce::Rectangle<float> (xFor (f) - 12.0f, area.getBottom() - 12.0f, 24.0f, 12.0f), juce::Justification::centred);
        const auto& d = s.display;
        const double binHz = s.getSampleRate() / s.getFftSize();
        juce::Path p;
        p.startNewSubPath (area.getX(), area.getY() + 4.0f);
        for (size_t k = 1; k < d.size(); ++k)
        {
            const double f = (double) k * binHz;
            if (f < 100.0 || f > 20000.0) continue;
            p.lineTo (xFor (f), area.getY() + 4.0f + (area.getHeight() - 20.0f) * juce::jlimit (0.0f, 1.0f, d[k] / 12.0f));
        }
        g.setColour (Colours::warn);
        g.strokePath (p, juce::PathStrokeType (1.4f));
        g.setColour (Colours::textDim);
        g.drawText (utf ("RECORTE POR FRECUENCIA (0 a 12 dB)"), area.reduced (8.0f, 4.0f).removeFromTop (12.0f), juce::Justification::right);
    }

private:
    ApogeoProcessor& proc;
    std::unique_ptr<Toggle> onBtn;
    std::unique_ptr<Knob> depth, thr;
};

//==============================================================================
class DynamicsView : public ModuleView
{
public:
    explicit DynamicsView (ApogeoProcessor& p) : proc (p)
    {
        const char* names[] { "MULTIBANDA", "GLUE", "TRANSIENTES", "DE-ESSER" };
        for (int i = 0; i < 4; ++i)
        {
            auto& b = sectionBtns[(size_t) i];
            b.setButtonText (names[i]);
            b.setClickingTogglesState (true);
            b.setRadioGroupId (4401);
            b.setBounds (292 + (i % 2) * 94, 12 + (i / 2) * 40, 90, 28);
            b.onClick = [this, i] { if (sectionBtns[(size_t) i].getToggleState() && section != i) { section = i; build(); } };
            addAndMakeVisible (b);
        }
        for (int i = 0; i < 5; ++i)
        {
            auto& b = bandBtns[(size_t) i];
            b.setButtonText (juce::String (i + 1));
            b.setClickingTogglesState (true);
            b.setRadioGroupId (4402);
            b.setBounds (596 + i * 34, 12, 30, 28);
            b.onClick = [this, i] { if (bandBtns[(size_t) i].getToggleState() && band != i) { band = i; build(); } };
            addChildComponent (b);
        }
        sectionBtns[0].setToggleState (true, juce::dontSendNotification);
        bandBtns[0].setToggleState (true, juce::dontSendNotification);
        build();
    }

    void paint (juce::Graphics& g) override
    {
        auto& d = proc.dynamics;
        auto v = [this] (const char* id) { return proc.apvts.getRawParameterValue (id)->load() > 0.5f; };
        auto gr = [] (float x) { return x > 0.05f ? "-" + juce::String (x, 1) + " dB" : juce::String ("0.0 dB"); };
        float mb = 0.0f;
        for (auto& x : d.bandGr) mb = juce::jmax (mb, x.load());
        const float pump = d.pumpDb.load();
        Readout r { g };
        r.line ("MULTIBANDA", v ("mb_on") ? gr (mb) : juce::String ("apagada"), v ("mb_on") ? Colours::text : Colours::textDim);
        r.line ("GLUE", v ("glue_on") ? gr (d.glueGr.load()) : juce::String ("apagado"), v ("glue_on") ? Colours::text : Colours::textDim);
        r.line ("DE-ESSER", v ("ds_on") ? gr (d.deessCut.load()) : juce::String ("apagado"), v ("ds_on") ? Colours::text : Colours::textDim);
        r.line ("BOMBEO", pump > 2.0f ? juce::String (pump, 1) + utf (" dB \xc2\xb7 corrigiendo") : juce::String ("no"),
                pump > 2.0f ? Colours::warn : Colours::good);

        if (section == 0)   // reducción por banda
        {
            const int nb = 3 + juce::jlimit (0, 2, (int) std::lround (proc.apvts.getRawParameterValue ("mb_bands")->load()));
            for (int b = 0; b < 5; ++b)
            {
                auto bar = juce::Rectangle<float> (596.0f + b * 34.0f, 42.0f, 30.0f, 4.0f);
                g.setColour (Colours::panelHi);
                g.fillRect (bar);
                if (b < nb)
                {
                    g.setColour (Colours::accent);
                    g.fillRect (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, d.bandGr[(size_t) b].load() / 12.0f)));
                }
            }
        }
    }

private:
    void build()
    {
        attachments.clear();
        combos.clear();
        comps.clear();
        for (auto& b : bandBtns) b.setVisible (section == 0);

        auto db = [] (double x) { return juce::String (x, 1) + " dB"; };
        auto ms = [] (double x) { return juce::String (x, x < 10.0 ? 1 : 0) + " ms"; };
        auto ratio = [] (double x) { return juce::String (x, 1) + ":1"; };
        auto hz = [] (double x) { return x >= 1000.0 ? juce::String (x / 1000.0, 2) + " kHz" : juce::String ((int) std::lround (x)) + " Hz"; };
        auto pctS = [] (double x) { return juce::String ((int) std::lround (x)) + " %"; };

        auto knob = [this] (const juce::String& id, const juce::String& title, std::function<juce::String (double)> f, int x, int w)
        {
            auto k = std::make_unique<Knob> (proc.apvts, id, title, std::move (f));
            k->setBounds (x, 0, w, 92);
            addAndMakeVisible (*k);
            comps.push_back (std::move (k));
        };
        auto toggle = [this] (const juce::String& id, const juce::String& text, juce::Rectangle<int> r, const juce::String& tip)
        {
            auto t = std::make_unique<Toggle> (proc.apvts, id, text);
            t->setBounds (r);
            t->setTooltip (tip);
            addAndMakeVisible (*t);
            comps.push_back (std::move (t));
        };
        auto combo = [this] (const juce::String& id, const juce::StringArray& items, juce::Rectangle<int> r)
        {
            auto c = std::make_unique<juce::ComboBox>();
            c->addItemList (items, 1);
            c->setBounds (r);
            addAndMakeVisible (*c);
            attachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, id, *c));
            combos.push_back (std::move (c));
        };

        if (section == 0)
        {
            const juce::String p = "m" + juce::String (band + 1) + "_";
            toggle ("mb_on", "ON", { 484, 12, 100, 28 }, utf ("Compresi\xc3\xb3n por bandas con crossover de fase lineal (no cambia el sonido si est\xc3\xa1 apagada)."));
            combo ("mb_bands", { "3 bandas", "4 bandas", "5 bandas" }, { 484, 52, 100, 28 });
            combo ("mb_ms", { "Stereo", "Mid/Side" }, { 596, 52, 166, 28 });
            knob (p + "thr", "UMBRAL", db, 770, 56);
            knob (p + "ratio", "RATIO", ratio, 826, 56);
            knob (p + "att", "ATAQUE", ms, 882, 56);
            knob (p + "rel", "RELEASE", ms, 938, 56);
            knob (p + "gain", "SALIDA", db, 994, 56);
            knob (p + "up", "ARRIBA", db, 1050, 56);
            if (band < 4) knob ("xo" + juce::String (band + 1), "CORTE", hz, 1106, 56);
        }
        else if (section == 1)
        {
            toggle ("glue_on", "GLUE", { 484, 12, 110, 28 }, utf ("Compresor de bus suave para pegar la mezcla."));
            toggle ("anti_pump", "ANTI-BOMBEO", { 484, 52, 110, 28 },
                    utf ("Saca los graves del detector y alarga el release si detecta bombeo audible."));
            knob ("glue_thr", "UMBRAL", db, 604, 70);
            knob ("glue_ratio", "RATIO", ratio, 674, 70);
            knob ("glue_att", "ATAQUE", ms, 744, 70);
            knob ("glue_rel", "RELEASE", ms, 814, 70);
            knob ("glue_gain", "GANANCIA", db, 884, 70);
            knob ("dyn_mix", "MEZCLA", pctS, 974, 80);
        }
        else if (section == 2)
        {
            toggle ("tr_on", "TRANSIENTES", { 484, 12, 110, 28 }, utf ("Realza o suaviza el golpe (ataque) y las colas (sustain)."));
            knob ("tr_att", "ATAQUE", pctS, 604, 76);
            knob ("tr_sus", "SUSTAIN", pctS, 680, 76);
        }
        else
        {
            toggle ("ds_on", "DE-ESSER", { 484, 12, 110, 28 }, utf ("Baja las eses y agudos filosos solo cuando aparecen."));
            toggle ("ds_wide", "MODO ANCHO", { 484, 52, 110, 28 }, utf ("Ancho: baja todo desde la frecuencia hacia arriba (shelf)."));
            knob ("ds_freq", "FRECUENCIA", hz, 604, 76);
            knob ("ds_thr", "UMBRAL", db, 680, 76);
            knob ("ds_range", "RANGO", db, 756, 76);
        }
        repaint();
    }

    ApogeoProcessor& proc;
    std::array<juce::TextButton, 4> sectionBtns;
    std::array<juce::TextButton, 5> bandBtns;
    std::vector<std::unique_ptr<juce::Component>> comps;
    std::vector<std::unique_ptr<juce::ComboBox>> combos;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> attachments;
    int section = 0, band = 0;
};

//==============================================================================
class SaturationView : public ModuleView
{
public:
    explicit SaturationView (ApogeoProcessor& p) : proc (p)
    {
        onBtn = std::make_unique<Toggle> (proc.apvts, "sat_on", utf ("SATURACI\xc3\x93N"));
        onBtn->setTooltip (utf ("Sobremuestreada x4. Las se\xc3\xb1" "ales bajas pasan sin cambio de nivel: solo se colorean los picos."));
        mode.addItemList (juce::StringArray { "Cinta", utf ("V\xc3\xa1lvula"), "Transistor" }, 1);
        modeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "sat_mode", mode);
        addAndMakeVisible (*onBtn);
        addAndMakeVisible (mode);

        auto db = [] (double x) { return juce::String (x, 1) + " dB"; };
        auto pc = [] (double x) { return juce::String ((int) std::lround (x)) + " %"; };
        const struct { const char* id; const char* title; bool isDb; } defs[] {
            { "sat_drive", "EMPUJE", true }, { "sat_low", "GRAVES", false }, { "sat_mid", "MEDIOS", false },
            { "sat_high", "AGUDOS", false }, { "sat_excite", "AIRE", false }, { "sat_sub", "SUB", false },
            { "sat_mix", "MEZCLA", false }, { "sat_out", "SALIDA", true } };
        for (auto& d : defs)
        {
            knobs.push_back (std::make_unique<Knob> (proc.apvts, d.id, d.title, d.isDb ? std::function<juce::String (double)> (db)
                                                                                         : std::function<juce::String (double)> (pc)));
            addAndMakeVisible (*knobs.back());
        }
        knobs[4]->setTooltip (utf ("Exciter: agrega arm\xc3\xb3nicos pares solo arriba de 6 kHz."));
        knobs[5]->setTooltip (utf ("Sub-arm\xc3\xb3nicos: genera la octava de abajo del grave. Usar con cuidado en club."));
    }

    void resized() override
    {
        onBtn->setBounds (296, 12, 128, 28);
        mode.setBounds (296, 52, 128, 28);
        for (size_t i = 0; i < knobs.size(); ++i)
            knobs[i]->setBounds (432 + (int) i * 74, 0, 72, 92);
    }

    void paint (juce::Graphics& g) override
    {
        auto v = [this] (const char* id) { return proc.apvts.getRawParameterValue (id)->load(); };
        const bool on = v ("sat_on") > 0.5f;
        const int m = juce::jlimit (0, 2, (int) std::lround (v ("sat_mode")));
        const juce::String modes[] { "Cinta", utf ("V\xc3\xa1lvula"), "Transistor" };
        Readout r { g };
        r.line ("ESTADO", on ? "activa" : "apagada", on ? Colours::accent : Colours::textDim);
        r.line (utf ("CAR\xc3\x81" "CTER"), modes[m]);
        r.line ("SOBREMUESTREO", "x4 (sin aliasing)");
        r.line ("EMPUJE", juce::String (v ("sat_drive"), 1) + " dB");

        // curva de transferencia con el empuje actual
        auto area = juce::Rectangle<float> (1028.0f, 8.0f, 128.0f, 76.0f);
        g.setColour (Colours::panelHi);
        g.fillRoundedRectangle (area, 6.0f);
        g.setColour (Colours::grid);
        g.drawLine (area.getX(), area.getCentreY(), area.getRight(), area.getCentreY(), 1.0f);
        g.drawLine (area.getCentreX(), area.getY(), area.getCentreX(), area.getBottom(), 1.0f);
        const double gain = std::pow (10.0, v ("sat_drive") / 20.0);
        juce::Path p;
        for (int i = 0; i <= 64; ++i)
        {
            const double x = -1.0 + 2.0 * i / 64.0;
            const double y = gain > 1.0001 ? orbita::shape ((orbita::SatMode) m, gain * x) / gain : x;
            const float px = area.getX() + (float) (i / 64.0) * area.getWidth();
            const float py = area.getCentreY() - (float) juce::jlimit (-1.0, 1.0, y) * (area.getHeight() * 0.45f);
            if (i == 0) p.startNewSubPath (px, py); else p.lineTo (px, py);
        }
        g.setColour (on ? Colours::warn : Colours::textDim);
        g.strokePath (p, juce::PathStrokeType (1.6f));
    }

private:
    ApogeoProcessor& proc;
    std::unique_ptr<Toggle> onBtn;
    juce::ComboBox mode;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeAttach;
    std::vector<std::unique_ptr<Knob>> knobs;
};

//==============================================================================
class StereoView : public ModuleView
{
public:
    explicit StereoView (ApogeoProcessor& p) : proc (p)
    {
        auto pc = [] (double x) { return juce::String ((int) std::lround (x)) + " %"; };
        auto hz = [] (double x) { return x >= 1000.0 ? juce::String (x / 1000.0, 1) + " kHz" : juce::String ((int) std::lround (x)) + " Hz"; };
        auto corr = [] (double x) { return juce::String (x / 100.0, 2); };
        onBtn = std::make_unique<Toggle> (proc.apvts, "st_on", utf ("EST\xc3\x89REO"));
        monoBtn = std::make_unique<Toggle> (proc.apvts, "st_mono", "GRAVES MONO");
        monoBtn->setTooltip (utf ("Pone en mono todo lo que est\xc3\xa1 por debajo del corte: el bajo y el kick quedan s\xc3\xb3lidos en el club."));
        corrBtn = std::make_unique<Toggle> (proc.apvts, "st_corr", "CORREGIR FASE");
        corrBtn->setTooltip (utf ("Si la correlaci\xc3\xb3n cae por debajo del m\xc3\xadnimo, baja el side lo justo (evita que algo desaparezca en mono)."));
        knobs.push_back (std::make_unique<Knob> (proc.apvts, "st_mono_freq", "CORTE MONO", hz));
        knobs.push_back (std::make_unique<Knob> (proc.apvts, "st_w_low", "GRAVES", pc));
        knobs.push_back (std::make_unique<Knob> (proc.apvts, "st_w_mid", "MEDIOS", pc));
        knobs.push_back (std::make_unique<Knob> (proc.apvts, "st_w_high", "AGUDOS", pc));
        knobs.push_back (std::make_unique<Knob> (proc.apvts, "st_high_freq", "CORTE AGUDOS", hz));
        knobs.push_back (std::make_unique<Knob> (proc.apvts, "st_corr_min", utf ("M\xc3\x8dNIMO"), corr));
        for (juce::Component* c : std::initializer_list<juce::Component*> { onBtn.get(), monoBtn.get(), corrBtn.get() })
            addAndMakeVisible (c);
        for (auto& k : knobs) addAndMakeVisible (*k);
    }

    void resized() override
    {
        onBtn->setBounds (296, 12, 128, 28);
        monoBtn->setBounds (296, 52, 128, 28);
        for (int i = 0; i < 5; ++i) knobs[(size_t) i]->setBounds (432 + i * 80, 0, 78, 92);
        corrBtn->setBounds (840, 12, 136, 28);
        knobs[5]->setBounds (986, 0, 78, 92);
    }

    void paint (juce::Graphics& g) override
    {
        const bool on = proc.apvts.getRawParameterValue ("st_on")->load() > 0.5f;
        const float c = proc.correlation.value.load(), lc = proc.stereo.lowCorrelation.load();
        const float red = proc.stereo.sideReductionDb.load();
        Readout r { g };
        r.line ("ESTADO", on ? "activo" : "neutro", on ? Colours::accent : Colours::textDim);
        r.line (utf ("CORRELACI\xc3\x93N"), juce::String (c, 2), c < 0.0f ? Colours::danger : (c < 0.3f ? Colours::warn : Colours::text));
        r.line ("CORR. GRAVES", juce::String (lc, 2), lc < 0.5f ? Colours::warn : Colours::text);
        r.line ("SIDE CORREGIDO", red > 0.05f ? "-" + juce::String (red, 1) + " dB" : juce::String ("0.0 dB"), red > 0.05f ? Colours::warn : Colours::text);
    }

private:
    ApogeoProcessor& proc;
    std::unique_ptr<Toggle> onBtn, monoBtn, corrBtn;
    std::vector<std::unique_ptr<Knob>> knobs;
};

//==============================================================================
class AnalysisView : public ModuleView
{
public:
    explicit AnalysisView (ApogeoProcessor& p) : proc (p)
    {
        juce::StringArray styles;
        for (auto& s : orbita::kStyles) styles.add (utf (s.name));
        style.addItemList (styles, 1);
        styleAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "style", style);
        style.setTooltip (utf ("Estilo: define la curva tonal objetivo, el loudness y el car\xc3\xa1" "cter de la cadena."));
        addAndMakeVisible (style);

        go.setColour (juce::TextButton::buttonColourId, Colours::accent.withAlpha (0.85f));
        go.setColour (juce::TextButton::textColourOffId, Colours::bg);
        go.onClick = [this]
        {
            if (proc.analysisState == ApogeoProcessor::AnalysisState::listening)
                proc.finishAnalysis();
            else
                proc.startAnalysis();
            tick();
        };
        addAndMakeVisible (go);

        undo.setButtonText ("DESHACER");
        undo.setTooltip (utf ("Vuelve todos los par\xc3\xa1metros a como estaban antes del an\xc3\xa1lisis."));
        undo.onClick = [this] { proc.undoAnalysis(); tick(); };
        addAndMakeVisible (undo);
        tick();
    }

    void tick() override
    {
        using S = ApogeoProcessor::AnalysisState;
        const auto st = proc.analysisState;
        juce::String txt = utf ("ANALIZAR Y MASTERIZAR");
        if (st == S::listening)
            txt = proc.analysisSeconds >= ApogeoProcessor::kAnalysisMinimum ? utf ("ESCUCHANDO \xc2\xb7 APLICAR YA")
                                                                            : utf ("ESCUCHANDO\xe2\x80\xa6");
        else if (st == S::done)
            txt = utf ("VOLVER A ANALIZAR");
        if (go.getButtonText() != txt) go.setButtonText (txt);
        undo.setEnabled (proc.canUndoAnalysis());
        repaint();
    }

    void resized() override
    {
        style.setBounds (296, 12, 236, 28);
        go.setBounds (296, 52, 160, 28);
        undo.setBounds (462, 52, 70, 28);
    }

    void paint (juce::Graphics& g) override
    {
        using S = ApogeoProcessor::AnalysisState;
        const auto st = proc.analysisState;
        Readout r { g };
        if (st == S::listening)
        {
            const double s = proc.analysisSeconds;
            r.line ("ESTADO", juce::String (juce::roundToInt (s)) + " de " + juce::String ((int) ApogeoProcessor::kAnalysisNeeded) + " s", Colours::accent);
        }
        else
            r.line ("ESTADO", st == S::done ? juce::String ("master aplicado") : utf ("listo para analizar"),
                    st == S::done ? Colours::good : Colours::textDim);
        const double bpm = proc.hostBpm.load();
        r.line ("BPM (ABLETON)", bpm > 0.0 ? juce::String (bpm, 1) : utf ("\xe2\x80\x94"));
        if (proc.analysis.valid)
        {
            r.line ("SECCIONES", juce::String (proc.analysis.drops) + utf (" drops \xc2\xb7 ") + juce::String (proc.analysis.breaks) + " breaks");
            r.line ("DROPS", juce::String (juce::roundToInt (proc.analysis.dropSeconds)) + " s en drops");
        }
        else
            r.line ("SECCIONES", utf ("\xe2\x80\x94"));

        // barra de progreso o lista de problemas
        auto area = juce::Rectangle<float> (548.0f, 6.0f, 608.0f, 80.0f);
        if (st == S::listening)
        {
            g.setColour (Colours::textDim);
            g.setFont (font (11.5f, false));
            g.drawFittedText (utf ("Reproduc\xc3\xad el tema desde Ableton (ideal: el drop m\xc3\xa1s fuerte). Cuando llegue a 20 s se aplica solo; "
                                   "con 8 s ya pod\xc3\xa9s tocar APLICAR YA."), area.removeFromTop (34.0f).toNearestInt(), juce::Justification::topLeft, 2);
            auto bar = area.removeFromTop (10.0f);
            g.setColour (Colours::panelHi);
            g.fillRoundedRectangle (bar, 4.0f);
            g.setColour (Colours::accent);
            g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * (float) juce::jlimit (0.0, 1.0, proc.analysisSeconds / ApogeoProcessor::kAnalysisNeeded)), 4.0f);
            return;
        }
        if (proc.problems.isEmpty())
        {
            g.setColour (Colours::textDim);
            g.setFont (font (11.5f, false));
            g.drawFittedText (utf ("Eleg\xc3\xad el estilo y toc\xc3\xa1 ANALIZAR Y MASTERIZAR: el plugin escucha el tema, detecta los problemas "
                                   "y configura toda la cadena (EQ, din\xc3\xa1mica, saturaci\xc3\xb3n, est\xc3\xa9reo y loudness). "
                                   "Despu\xc3\xa9s pod\xc3\xa9s ajustar cada m\xc3\xb3" "dulo a mano o DESHACER."),
                              area.toNearestInt(), juce::Justification::topLeft, 4);
            return;
        }
        g.setColour (Colours::textDim);
        g.setFont (font (10.0f, true, 0.08f));
        g.drawText ("DETECTADO Y CORREGIDO", area.removeFromTop (14.0f), juce::Justification::left);
        g.setFont (font (11.0f, false));
        for (int i = 0; i < juce::jmin (8, proc.problems.size()); ++i)
        {
            const auto cell = juce::Rectangle<float> (area.getX() + (i / 4) * 304.0f, area.getY() + (i % 4) * 16.0f, 300.0f, 16.0f);
            g.setColour (Colours::warn);
            g.fillEllipse (cell.getX(), cell.getCentreY() - 2.5f, 5.0f, 5.0f);
            g.setColour (Colours::text);
            g.drawText (proc.problems[i], cell.withTrimmedLeft (10.0f), juce::Justification::centredLeft, true);
        }
    }

private:
    ApogeoProcessor& proc;
    juce::ComboBox style;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> styleAttach;
    juce::TextButton go, undo;
};

//==============================================================================
class ReferenceView : public ModuleView
{
public:
    explicit ReferenceView (ApogeoProcessor& p) : proc (p)
    {
        load.setButtonText ("CARGAR");
        load.setTooltip (utf ("Carg\xc3\xa1 un tema comercial (WAV, AIFF, FLAC, MP3, OGG) del estilo que busc\xc3\xa1s."));
        load.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> (utf ("Eleg\xc3\xad el tema de referencia"), juce::File(),
                                                           "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
                                  {
                                      if (fc.getResult().existsAsFile())
                                          proc.loadReferenceFile (fc.getResult());
                                  });
        };
        listen.setButtonText ("ESCUCHAR REF");
        listen.setClickingTogglesState (true);
        listen.setTooltip (utf ("A/B: escuch\xc3\xa1 la referencia al mismo loudness que tu master, siguiendo la posici\xc3\xb3n de Ableton."));
        listen.onClick = [this] { proc.refListen.store (listen.getToggleState()); };

        const char* names[] { "TONO", "ANCHO", utf8Din(), "LOUDNESS", "TODO" };
        for (int i = 0; i < 5; ++i)
        {
            auto& b = match[(size_t) i];
            b.setButtonText (utf (names[i]));
            b.onClick = [this, i]
            {
                switch (i)
                {
                    case 0: proc.matchTone(); break;
                    case 1: proc.matchWidth(); break;
                    case 2: proc.matchDynamics(); break;
                    case 3: proc.matchLoudness(); break;
                    default: proc.matchAll(); break;
                }
            };
            addAndMakeVisible (b);
        }
        match[0].setTooltip (utf ("Ajusta la EQ para acercar el balance tonal al de la referencia (requiere ANALIZAR antes)."));
        match[1].setTooltip (utf ("Ajusta el ancho est\xc3\xa9reo de medios y agudos al de la referencia."));
        match[2].setTooltip (utf ("Ajusta el glue y el techo para una densidad parecida a la referencia."));
        match[3].setTooltip (utf ("Pone el objetivo de loudness igual al de la referencia."));
        addAndMakeVisible (load);
        addAndMakeVisible (listen);
    }

    void tick() override
    {
        const bool has = proc.getReference() != nullptr;
        listen.setEnabled (has);
        if (listen.getToggleState() != proc.refListen.load())
            listen.setToggleState (proc.refListen.load(), juce::dontSendNotification);
        for (int i = 0; i < 5; ++i)
            match[(size_t) i].setEnabled (has && (i == 3 || proc.analysis.valid));
        repaint();
    }

    void resized() override
    {
        load.setBounds (296, 12, 100, 28);
        listen.setBounds (402, 12, 130, 28);
        const int w[] { 58, 62, 76, 80, 50 };
        int x = 296;
        for (int i = 0; i < 5; ++i) { match[(size_t) i].setBounds (x, 52, w[i], 28); x += w[i] + 4; }
    }

    void paint (juce::Graphics& g) override
    {
        const auto* ref = proc.getReference();
        Readout r { g };
        if (ref != nullptr)
        {
            r.line ("REFERENCIA", ref->name.substring (0, 22), Colours::accent2);
            r.line ("LOUDNESS", juce::String (ref->lufs, 1) + utf (" LUFS \xc2\xb7 LRA ") + juce::String (ref->lra, 1));
            r.line ("PLR", juce::String (ref->truePeak - ref->lufs, 1) + " dB (TP " + juce::String (ref->truePeak, 1) + ")");
            r.line ("A/B", proc.refListen.load() ? "REF a " + signedDb (proc.refGainDb.load()) + " dB" : juce::String ("master"),
                    proc.refListen.load() ? Colours::accent2 : Colours::text);
        }
        else
            r.line ("REFERENCIA", proc.refLoading.load() ? utf ("analizando\xe2\x80\xa6") : juce::String ("ninguna"), Colours::textDim);

        auto area = juce::Rectangle<float> (640.0f, 4.0f, 516.0f, 84.0f);
        if (ref == nullptr)
        {
            g.setColour (proc.refError.isNotEmpty() ? Colours::danger : Colours::textDim);
            g.setFont (font (11.5f, false));
            g.drawFittedText (proc.refError.isNotEmpty() ? proc.refError
                              : utf ("Carg\xc3\xa1 un tema de referencia para compararlo a igual loudness e igualar tono, ancho, "
                                     "densidad y loudness. Para TONO/ANCHO/DIN\xc3\x81MICA primero us\xc3\xa1 ANALIZAR en la primera pesta\xc3\xb1" "a."),
                              area.toNearestInt(), juce::Justification::topLeft, 4);
            return;
        }

        // comparación tonal: referencia vs mezcla (tercios de octava, inclinación incluida)
        g.setColour (Colours::panelHi);
        g.fillRoundedRectangle (area, 6.0f);
        auto plot = area.reduced (8.0f, 6.0f);
        auto x = [&] (int b) { return plot.getX() + plot.getWidth() * b / (float) (orbita::kThirdBands - 1); };
        auto y = [&] (float db) { return plot.getCentreY() - juce::jlimit (-12.0f, 12.0f, db) / 12.0f * plot.getHeight() * 0.5f; };
        auto curve = [&] (const std::array<float, orbita::kThirdBands>& s, juce::Colour c)
        {
            juce::Path p;
            for (int b = 0; b < orbita::kThirdBands; ++b)
                if (b == 0) p.startNewSubPath (x (b), y (s[(size_t) b])); else p.lineTo (x (b), y (s[(size_t) b]));
            g.setColour (c);
            g.strokePath (p, juce::PathStrokeType (1.6f));
        };
        curve (ref->spectrum, Colours::accent2);
        if (proc.analysis.valid) curve (proc.analysis.loudSpectrum, Colours::accent);
        g.setFont (font (9.5f, true, 0.06f));
        g.setColour (Colours::accent2);
        g.drawText ("REFERENCIA", plot.removeFromTop (12.0f), juce::Justification::right);
        g.setColour (proc.analysis.valid ? Colours::accent : Colours::textDim);
        g.drawText (proc.analysis.valid ? juce::String ("TU MEZCLA") : utf ("TU MEZCLA: FALTA ANALIZAR"), plot.removeFromTop (12.0f), juce::Justification::right);
    }

private:
    static const char* utf8Din() { return "DIN\xc3\x81MICA"; }
    ApogeoProcessor& proc;
    juce::TextButton load, listen;
    std::array<juce::TextButton, 5> match;
    std::unique_ptr<juce::FileChooser> chooser;
};

//==============================================================================
class OutputView : public ModuleView
{
public:
    explicit OutputView (ApogeoProcessor& p) : proc (p)
    {
        const struct { const char* id; juce::Rectangle<int> r; } combos[] {
            { "chain_order", { 296, 12, 236, 28 } }, { "mon_mode", { 538, 12, 150, 28 } },
            { "mon_solo", { 694, 12, 140, 28 } }, { "mon_delta", { 840, 12, 160, 28 } },
            { "mon_sim", { 296, 52, 236, 28 } }, { "mon_codec", { 538, 52, 210, 28 } },
            { "dither", { 910, 52, 130, 28 } } };
        for (auto& c : combos)
        {
            auto box = std::make_unique<juce::ComboBox>();
            if (auto* param = dynamic_cast<juce::AudioParameterChoice*> (proc.apvts.getParameter (c.id)))
                box->addItemList (param->choices, 1);
            box->setBounds (c.r);
            addAndMakeVisible (*box);
            attachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, c.id, *box));
            boxes.push_back (std::move (box));
        }
        boxes[0]->setTooltip (utf ("Orden de los m\xc3\xb3" "dulos. El loudness final siempre va \xc3\xbaltimo."));
        boxes[3]->setTooltip (utf ("Delta: escuch\xc3\xa1 solo lo que agrega o saca un m\xc3\xb3" "dulo."));
        boxes[5]->setTooltip (utf ("Simulaci\xc3\xb3n aproximada del c\xc3\xb3" "dec (no es el codificador real): sirve para ver si clipea."));
        boxes[6]->setTooltip (utf ("Dither para exportar a 16 o 24 bit. Usalo solo en el export final."));
        bypass = std::make_unique<Toggle> (proc.apvts, "mon_bypass", "BYPASS IGUALADO");
        bypass->setTooltip (utf ("Escuch\xc3\xa1 la mezcla original al mismo loudness que el master (comparaci\xc3\xb3n honesta)."));
        bypass->setBounds (754, 52, 150, 28);
        shaping = std::make_unique<Toggle> (proc.apvts, "dither_shape", "SHAPING");
        shaping->setBounds (1046, 52, 110, 28);
        addAndMakeVisible (*bypass);
        addAndMakeVisible (*shaping);
        off.setButtonText ("APAGAR MONITOREO");
        off.onClick = [this]
        {
            for (auto* id : { "mon_bypass", "mon_mode", "mon_solo", "mon_delta", "mon_sim", "mon_codec" })
                if (auto* prm = proc.apvts.getParameter (id))
                    prm->setValueNotifyingHost (prm->getDefaultValue());
            proc.refListen.store (false);
        };
        off.setBounds (1006, 12, 150, 28);
        addAndMakeVisible (off);
    }

    void tick() override
    {
        off.setEnabled (proc.isMonitoring());
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const bool mon = proc.isMonitoring();
        const int codec = (int) std::lround (proc.apvts.getRawParameterValue ("mon_codec")->load());
        const int d = (int) std::lround (proc.apvts.getRawParameterValue ("dither")->load());
        Readout r { g };
        r.line ("ESCUCHANDO", mon ? proc.monitoringDescription().substring (0, 26) : juce::String ("master (exportable)"),
                mon ? Colours::warn : Colours::good);
        if (codec > 0)
        {
            const float tp = proc.codecPeak.truePeakDb();
            r.line (utf ("TP DESPU\xc3\x89S DEL C\xc3\x93" "DEC"), juce::String (tp, 1) + " dBTP", tp > 0.0f ? Colours::danger : Colours::text);
        }
        else
            r.line ("DITHER", d == 0 ? juce::String ("apagado") : (d == 1 ? juce::String ("24 bit") : juce::String ("16 bit")));
        const double ms = 1000.0 * proc.latencySamples.load() / juce::jmax (1.0, proc.currentSampleRate.load());
        r.line ("LATENCIA TOTAL", juce::String (ms, 1) + " ms");
        r.line ("SEGURIDAD", utf ("techo + anti-NaN activos"), Colours::textDim);
    }

private:
    ApogeoProcessor& proc;
    std::vector<std::unique_ptr<juce::ComboBox>> boxes;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> attachments;
    std::unique_ptr<Toggle> bypass, shaping;
    juce::TextButton off;
};
} // namespace apogeo::views
