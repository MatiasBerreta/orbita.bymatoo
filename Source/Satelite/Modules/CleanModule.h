#pragma once

// Módulo 2 · LIMPIEZA: high-pass y low-pass automáticos + gate/expansor para colas y ruidos.

#include "ModuleBase.h"
#include "../Dsp/Filters.h"
#include "../Dsp/Gate.h"

namespace satelite
{
class CleanModule
{
public:
    static int slopeToOrder (int idx) { return idx <= 0 ? 2 : idx == 1 ? 4 : 8; }

    static void addParams (Layout& l)
    {
        using namespace params;
        const juce::StringArray slopes { "12 dB/oct", "24 dB/oct", "48 dB/oct" };
        addBool (l, "hpf_on", "HPF", false);
        addFloat (l, "hpf_freq", "HPF frecuencia", 20.0f, 1000.0f, 30.0f, "Hz", 120.0f, 0);
        addChoice (l, "hpf_slope", "HPF pendiente", slopes, 1);
        addBool (l, "lpf_on", "LPF", false);
        addFloat (l, "lpf_freq", "LPF frecuencia", 1000.0f, 20000.0f, 18000.0f, "Hz", 6000.0f, 0);
        addChoice (l, "lpf_slope", "LPF pendiente", slopes, 0);
        addBool (l, "gate_on", "Gate", false);
        addFloat (l, "gate_thr", "Gate umbral", -80.0f, 0.0f, -50.0f, "dB");
        addFloat (l, "gate_ratio", "Gate ratio", 1.2f, 20.0f, 2.0f, ":1", 4.0f);
        addFloat (l, "gate_range", "Gate rango", 0.0f, 60.0f, 18.0f, "dB");
        addFloat (l, "gate_att", "Gate ataque", 0.1f, 20.0f, 1.0f, "ms", 2.0f);
        addFloat (l, "gate_hold", "Gate hold", 0.0f, 250.0f, 30.0f, "ms", 50.0f, 0);
        addFloat (l, "gate_rel", "Gate release", 5.0f, 1000.0f, 120.0f, "ms", 120.0f, 0);
    }

    void attach (juce::AudioProcessorValueTreeState& s)
    {
        hpfOn.attach (s, "hpf_on"); hpfFreq.attach (s, "hpf_freq"); hpfSlope.attach (s, "hpf_slope");
        lpfOn.attach (s, "lpf_on"); lpfFreq.attach (s, "lpf_freq"); lpfSlope.attach (s, "lpf_slope");
        gateOn.attach (s, "gate_on"); gateThr.attach (s, "gate_thr"); gateRatio.attach (s, "gate_ratio");
        gateRange.attach (s, "gate_range"); gateAtt.attach (s, "gate_att"); gateHold.attach (s, "gate_hold");
        gateRel.attach (s, "gate_rel");
    }

    void prepare (double sampleRate, int maxBlock)
    {
        sr = sampleRate;
        xf.prepare (maxBlock);
        hpf.prepare (sr); lpf.prepare (sr); gate.prepare (sr);
        wasHpf = wasLpf = false;
    }

    void process (float* const* x, int numCh, int n)
    {
        const bool h = hpfOn.on(), l = lpfOn.on();
        auto run = [&] (dsp::ButterFilter& f, bool on, bool& was, dsp::ButterFilter::Kind k, float freq, int order)
        {
            if (! on && ! was) return;
            const bool fading = on != was && xf.fits (n);
            if (on && ! was) f.reset();
            if (fading) xf.store (x, numCh, n);
            f.set (k, freq, order);
            f.process (x, numCh, n);
            if (fading) xf.blend (x, numCh, n, on);
            else if (! on) { /* bloque más grande que lo previsto: corte directo */ }
            was = on;
        };
        // al apagar, el filtro procesa un bloque más y se funde a seco
        run (hpf, h, wasHpf, dsp::ButterFilter::HighPass, hpfFreq(), slopeToOrder (hpfSlope.index()));
        run (lpf, l, wasLpf, dsp::ButterFilter::LowPass, lpfFreq(), slopeToOrder (lpfSlope.index()));

        dsp::Gate::Settings g;
        g.on = gateOn.on(); g.thresholdDb = gateThr(); g.ratio = gateRatio(); g.rangeDb = gateRange();
        g.attackMs = gateAtt(); g.holdMs = gateHold(); g.releaseMs = gateRel();
        gate.setSettings (g);
        gate.process (x, numCh, n);
    }

    // Respuesta en magnitud de los filtros (para dibujar y estimar el espectro de salida)
    double magnitude (double f) const
    {
        double m = 1.0;
        if (hpfOn.on()) m *= hpf.magnitude (f);
        if (lpfOn.on()) m *= lpf.magnitude (f);
        return m;
    }

    // ------------------------------------------------------------------ automático
    static Changes autoSettings (const AutoContext& c)
    {
        Changes ch;
        const int t = c.type;

        // High-pass: subsónico en kick/bajo, en el resto por debajo de donde empieza el contenido
        if (c.isLowEnd())
        {
            ch.push_back ({ "hpf_on", 1.0f });
            ch.push_back ({ "hpf_freq", t == kBajo ? 25.0f : 22.0f });
            ch.push_back ({ "hpf_slope", 1.0f });
        }
        else if (c.hasSpectrum())
        {
            float lo = 30.0f, hi = 100.0f;
            switch (t)
            {
                case kDrums:     lo = 30;  hi = 100; break;
                case kClapSnare: lo = 100; hi = 180; break;
                case kHatPerc:   lo = 200; hi = 450; break;
                case kLead:      lo = 80;  hi = 200; break;
                case kSynth:     lo = 60;  hi = 150; break;
                case kPad:       lo = 100; hi = 250; break;
                case kFx:        lo = 60;  hi = 200; break;
                case kVoz:       lo = 70;  hi = 120; break;
                default:         lo = 30;  hi = 100; break;
            }
            const double start = c.analyzer->cumulativeHz (0.005);
            const float f = juce::jlimit (lo, hi, (float) (start * 0.8));
            ch.push_back ({ "hpf_on", 1.0f });
            ch.push_back ({ "hpf_freq", f });
            ch.push_back ({ "hpf_slope", 1.0f });
        }

        // Low-pass: solo donde no hay contenido útil arriba (kick, bajo, pads, synths)
        bool lpf = false;
        if (c.hasSpectrum() && (t == kKick || t == kBajo || t == kPad || t == kSynth || t == kOtro))
        {
            const double top = c.analyzer->cumulativeHz (0.998);
            const float minF = t == kKick ? 8000.0f : t == kBajo ? 6000.0f : t == kPad ? 9000.0f : 11000.0f;
            const float f = juce::jlimit (minF, 20000.0f, (float) (top * 1.5));
            if (top < 12000.0 && f < 18000.0f)
            {
                lpf = true;
                ch.push_back ({ "lpf_freq", f });
                ch.push_back ({ "lpf_slope", 0.0f });
            }
        }
        ch.push_back ({ "lpf_on", lpf ? 1.0f : 0.0f });

        // Gate/expansor: solo en fuentes con pausas claras (drums y voz)
        const bool gateType = t == kKick || t == kClapSnare || t == kHatPerc || t == kDrums || t == kDrumsKick || t == kVoz;
        const float d = c.levelP90 - c.noiseP10;
        if (gateType && c.noiseP10 > -100.0f && d > 18.0f)
        {
            const bool voz = t == kVoz;
            ch.push_back ({ "gate_on", 1.0f });
            ch.push_back ({ "gate_thr", juce::jlimit (-80.0f, -10.0f, c.noiseP10 + 0.3f * d + 3.0f) });
            ch.push_back ({ "gate_ratio", voz ? 2.0f : 4.0f });
            ch.push_back ({ "gate_range", voz ? 10.0f : 18.0f });
            ch.push_back ({ "gate_att", 0.5f });
            ch.push_back ({ "gate_hold", t == kHatPerc ? 10.0f : 25.0f });
            ch.push_back ({ "gate_rel", t == kKick ? 80.0f : t == kHatPerc ? 40.0f : voz ? 150.0f : 120.0f });
        }
        else
        {
            ch.push_back ({ "gate_on", 0.0f });
        }
        return ch;
    }

    dsp::Gate gate;

private:
    PRef hpfOn, hpfFreq, hpfSlope, lpfOn, lpfFreq, lpfSlope, gateOn, gateThr, gateRatio, gateRange, gateAtt, gateHold, gateRel;
    dsp::ButterFilter hpf, lpf;
    Crossfade xf;
    double sr = 48000.0;
    bool wasHpf = false, wasLpf = false;
};
} // namespace satelite
