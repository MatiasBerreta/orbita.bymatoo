#pragma once

// Módulo 6 · COLOR: de-esser (antes de la dinámica) y saturación (después).
// Saturación de tres caracteres (cinta, válvula, transistor) con antialiasing por antiderivada
// (ADAA): sin sobremuestreo y sin latencia, así toda la cadena sigue en 0 muestras.
// De-esser dinámico: un shelf de agudos que solo baja cuando hay eses (a 0 dB es transparente,
// no colorea nada cuando no actúa). La detección es relativa
// (banda alta contra banda completa): no depende del nivel de la pista.

#include "ModuleBase.h"
#include "../Dsp/Dynamics.h"

namespace satelite
{
namespace dsp
{
// Saturador con ADAA de primer orden. modo 0 cinta (tanh simétrica, suave),
// 1 válvula (asimétrica: armónicos pares), 2 transistor (más dura, x/(1+|x|)).
class Saturator
{
public:
    void reset() { prev = {}; prevF = {}; }

    static double f (int mode, double x)
    {
        switch (mode)
        {
            case 1:  return std::tanh (x + kBias) - std::tanh (kBias);
            case 2:  return x / (1.0 + std::fabs (x));
            default: return std::tanh (x);
        }
    }
    static double F (int mode, double x)   // antiderivada de f
    {
        auto lcosh = [] (double v) { const double a = std::fabs (v); return a > 30.0 ? a - 0.69314718 : std::log (std::cosh (v)); };
        switch (mode)
        {
            case 1:  return lcosh (x + kBias) - x * std::tanh (kBias);
            case 2:  { const double a = std::fabs (x); return a - std::log1p (a); }
            default: return lcosh (x);
        }
    }

    inline double process (int ch, int mode, double x)
    {
        const double d = x - prev[(size_t) ch];
        const double Fx = F (mode, x);
        const double y = std::fabs (d) > 1.0e-5 ? (Fx - prevF[(size_t) ch]) / d : f (mode, 0.5 * (x + prev[(size_t) ch]));
        prev[(size_t) ch] = x; prevF[(size_t) ch] = Fx;
        return y;
    }

    static constexpr double kBias = 0.25;

private:
    std::array<double, 2> prev {}, prevF {};
};
} // namespace dsp

class ColorModule
{
public:
    static void addParams (Layout& l)
    {
        using namespace params;
        addBool (l, "ds_on", "De-esser", false);
        addFloat (l, "ds_freq", "De-esser frecuencia", 3000.0f, 12000.0f, 6500.0f, "Hz", 6500.0f, 0);
        addFloat (l, "ds_thr", "De-esser umbral (relativo)", -30.0f, 0.0f, -8.0f, "dB");
        addFloat (l, "ds_range", "De-esser rango", 0.0f, 18.0f, 8.0f, "dB");

        addBool (l, "sat_on", "Saturación", false);
        addChoice (l, "sat_mode", "Saturación carácter", { "Cinta", "Valvula", "Transistor" }, 0);
        addFloat (l, "sat_drive", "Saturación drive", 0.0f, 24.0f, 3.0f, "dB");
        addFloat (l, "sat_mix", "Saturación mezcla", 0.0f, 100.0f, 100.0f, "%", 0.0f, 0);
        addFloat (l, "sat_tone", "Saturación tono", -6.0f, 6.0f, 0.0f, "dB");
        addBool (l, "sat_comp", "Saturación compensar nivel", true);
    }

    void attach (juce::AudioProcessorValueTreeState& s)
    {
        dsOn.attach (s, "ds_on"); dsFreq.attach (s, "ds_freq"); dsThr.attach (s, "ds_thr"); dsRange.attach (s, "ds_range");
        satOn.attach (s, "sat_on"); satMode.attach (s, "sat_mode"); satDrive.attach (s, "sat_drive"); satMix.attach (s, "sat_mix");
        satTone.attach (s, "sat_tone"); satComp.attach (s, "sat_comp");
    }

    void prepare (double sampleRate, int)
    {
        sr = sampleRate;
        fade = 1.0 - std::exp (-1.0 / (0.02 * sr));
        dsAmt = satAmt = 0.0; lastFreq = -1.0f; lastTone = 1000.0f;
        for (auto& h : dsHp) h.clear();
        for (auto& sh : dsShelf) { sh.clear(); sh.c = dsp::design::highShelf (6500.0, 0.7071, 0.0, sr); }
        shelfGainDb = 0.0; shelfCounter = 0;
        envHi = envFull = 0.0; dsGrDb = 0.0;
        dsAtt = std::exp (-1.0 / (0.0008 * sr)); dsRel = std::exp (-1.0 / (0.060 * sr));
        dsGrSmooth = std::exp (-1.0 / (0.002 * sr));
        sat.reset();
        for (auto& d : dc) d = {};
        dcCoef = std::exp (-2.0 * juce::MathConstants<double>::pi * 8.0 / sr);
        for (auto& t : toneLp) t.clear();
        rmsIn = rmsOut = 1.0e-6; rmsCoef = std::exp (-1.0 / (0.4 * sr));
        compGain = 1.0;
        modeNow = satMode.index();
    }

    // ---------------------------------------------------------------- de-esser
    void processDeEss (float* const* x, int numCh, int n)
    {
        const double target = dsOn.on() ? 1.0 : 0.0;
        if (target == 0.0 && dsAmt < 1.0e-4) { dsAmt = 0.0; dsNow.store (0.0f); return; }
        if (dsFreq() != lastFreq)
        {
            lastFreq = dsFreq();
            const auto c = dsp::design::highpass (juce::jlimit (1000.0, sr * 0.45, (double) lastFreq), 0.7071, sr);
            for (auto& h : dsHp) h.c = c;
            shelfGainDb = 1000.0;   // fuerza el recálculo del shelf
        }
        const double thr = dsThr(), range = dsRange();
        double maxGr = 0.0;
        for (int i = 0; i < n; ++i)
        {
            dsAmt += fade * (target - dsAmt);
            double dHi = 0.0, dFull = 0.0;
            for (int c = 0; c < numCh && c < 2; ++c)
            {
                dHi = std::fmax (dHi, std::fabs (dsHp[(size_t) c].process (x[c][i])));
                dFull = std::fmax (dFull, std::fabs (x[c][i]));
            }
            envHi = dHi > envHi ? dHi + dsAtt * (envHi - dHi) : dHi + dsRel * (envHi - dHi);
            envFull = dFull > envFull ? dFull + dsAtt * (envFull - dFull) : dFull + dsRel * (envFull - dFull);
            double targetGr = 0.0;
            if (envFull > 1.0e-3)   // -60 dBFS: en silencio no actúa
            {
                const double rel = dsp::linToDb (envHi + 1.0e-12) - dsp::linToDb (envFull + 1.0e-12);
                const double over = rel - thr;
                if (over > 0.0) targetGr = -std::fmin (range, over * 1.5);
            }
            dsGrDb = targetGr + dsGrSmooth * (dsGrDb - targetGr);
            // shelf dinámico: se recalcula cada 16 muestras (a 0 dB es transparente)
            if ((shelfCounter++ & 15) == 0)
            {
                const double gNow = dsGrDb * dsAmt;
                if (std::fabs (gNow - shelfGainDb) > 0.01)
                {
                    shelfGainDb = gNow;
                    const auto cf = dsp::design::highShelf (juce::jlimit (1000.0, sr * 0.45, (double) lastFreq), 0.7071, shelfGainDb, sr);
                    for (auto& sh : dsShelf) sh.c = cf;
                }
            }
            for (int c = 0; c < numCh && c < 2; ++c) x[c][i] = dsShelf[(size_t) c].process (x[c][i]);
            maxGr = std::fmin (maxGr, dsGrDb * dsAmt);
        }
        dsNow.store ((float) maxGr);
    }

    // ---------------------------------------------------------------- saturación
    void processSat (float* const* x, int numCh, int n)
    {
        const double target = satOn.on() ? 1.0 : 0.0;
        if (target == 0.0 && satAmt < 1.0e-4) { satAmt = 0.0; satNow.store (0.0f); return; }

        const int mode = satMode.index();
        if (mode != modeNow) { modeNow = mode; sat.reset(); }
        const double drive = dsp::dbToLin (satDrive());
        const double mix = satMix() / 100.0;
        const bool comp = satComp.on();
        // tono: inclinación del húmedo (negativo = más oscuro, tipo cinta)
        if (satTone() != lastTone)
        {
            lastTone = satTone();
            const auto c = dsp::design::highShelf (3000.0, 0.7071, (double) lastTone, sr);
            for (auto& t : toneLp) t.c = c;
        }
        // compensación estática aproximada del drive (después la fina por RMS)
        const double staticComp = 1.0 / (mode == 2 ? std::fmax (1.0, drive * 0.6) : std::fmax (1.0, drive * 0.75));

        double peakDiff = 0.0;
        for (int i = 0; i < n; ++i)
        {
            satAmt += fade * (target - satAmt);
            double inSq = 0.0, outSq = 0.0;
            for (int c = 0; c < numCh && c < 2; ++c)
            {
                const double in = x[c][i];
                double w = sat.process (c, mode, in * drive);
                // bloqueo de continua (la válvula es asimétrica)
                auto& d = dc[(size_t) c];
                const double y = w - d.x1 + dcCoef * d.y1; d.x1 = w; d.y1 = y; w = y;
                w = toneLp[(size_t) c].process ((float) w);
                w *= staticComp * (comp ? compGain : 1.0);
                const double wet = in + mix * (w - in);
                const double out = in + satAmt * (wet - in);
                inSq += in * in; outSq += out * out;
                peakDiff = std::fmax (peakDiff, std::fabs (out - in));
                x[c][i] = (float) out;
            }
            // compensación fina: iguala el RMS lento de salida al de entrada (±6 dB, sin bombeo)
            rmsIn = inSq + rmsCoef * (rmsIn - inSq);
            rmsOut = outSq + rmsCoef * (rmsOut - outSq);
            if (comp && rmsIn > 1.0e-8)
            {
                const double want = std::sqrt (rmsIn / std::fmax (1.0e-12, rmsOut)) * compGain;
                compGain += 0.00002 * (juce::jlimit (0.5, 2.0, want) - compGain);
            }
        }
        satNow.store ((float) dsp::linToDb (1.0 + peakDiff));
    }

    // Respuesta en magnitud aproximada (solo el tono del húmedo; el resto no es lineal)
    double magnitude (double) const { return 1.0; }

    // ---------------------------------------------------------------- automático
    static Changes autoSettings (const AutoContext& c)
    {
        Changes ch;
        const int t = c.type;

        // de-esser: voz siempre; busca la frecuencia de la sibilancia (pico entre 4,5 y 10 kHz)
        const bool ds = t == kVoz;
        ch.push_back ({ "ds_on", ds ? 1.0f : 0.0f });
        if (ds)
        {
            float best = 6500.0f;
            if (c.hasSpectrum())
            {
                double bestDb = -1.0e9;
                for (double f = 4500.0; f <= 10000.0; f *= 1.12246)   // 1/6 de octava
                {
                    const double db = c.analyzer->bandDb (f / 1.06, f * 1.06);
                    if (db > bestDb) { bestDb = db; best = (float) f; }
                }
                best *= 0.85f;   // el pasa-altos arranca un poco antes del pico
            }
            ch.push_back ({ "ds_freq", juce::jlimit (3000.0f, 12000.0f, best) });
            ch.push_back ({ "ds_thr", -8.0f });
            ch.push_back ({ "ds_range", 8.0f });
        }

        // saturación por tipo: color sutil, nunca cambia el sonido de la producción
        struct Sat { bool on; int mode; float drive, mix, tone; };
        Sat s { false, 0, 0, 100, 0 };
        switch (t)
        {
            case kKick:      s = { true, 1, 3.0f, 40.0f, 0.0f }; break;
            case kDrumsKick:
            case kDrums:     s = { true, 0, 4.0f, 100.0f, -1.0f }; break;   // cinta: redondea picos
            case kClapSnare: s = { true, 0, 3.0f, 70.0f, 0.0f }; break;
            case kBajo:      s = { true, 1, 6.0f, 45.0f, 0.0f }; break;    // armónicos: se escucha en parlantes chicos
            case kLead:      s = { true, 1, 3.0f, 50.0f, 0.0f }; break;
            case kSynth:     s = { true, 0, 2.0f, 60.0f, 0.0f }; break;
            case kPad:       s = { true, 0, 2.0f, 50.0f, -1.5f }; break;
            case kVoz:       s = { true, 0, 2.0f, 40.0f, 0.0f }; break;
            case kMixBus:    s = { true, 0, 1.5f, 100.0f, 0.0f }; break;
            default:         break;   // hats, FX, otro: sin color
        }
        ch.push_back ({ "sat_on", s.on ? 1.0f : 0.0f });
        if (s.on)
        {
            ch.push_back ({ "sat_mode", (float) s.mode });
            ch.push_back ({ "sat_drive", s.drive });
            ch.push_back ({ "sat_mix", s.mix });
            ch.push_back ({ "sat_tone", s.tone });
            ch.push_back ({ "sat_comp", 1.0f });
        }
        return ch;
    }

    std::atomic<float> dsNow { 0.0f }, satNow { 0.0f };

private:
    PRef dsOn, dsFreq, dsThr, dsRange, satOn, satMode, satDrive, satMix, satTone, satComp;
    std::array<dsp::Biquad, 2> dsHp {}, dsShelf {}, toneLp {};
    double shelfGainDb = 0.0;
    unsigned shelfCounter = 0;
    dsp::Saturator sat;
    struct Dc { double x1 = 0.0, y1 = 0.0; };
    std::array<Dc, 2> dc {};
    double sr = 48000.0, fade = 0.001, dsAmt = 0.0, satAmt = 0.0;
    double envHi = 0.0, envFull = 0.0, dsGrDb = 0.0, dsAtt = 0.9, dsRel = 0.99, dsGrSmooth = 0.9;
    double dcCoef = 0.999, rmsIn = 1.0e-6, rmsOut = 1.0e-6, rmsCoef = 0.999, compGain = 1.0;
    float lastFreq = -1.0f, lastTone = 1000.0f;
    int modeNow = 0;
};
} // namespace satelite
