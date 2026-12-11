#pragma once

// Módulo 9 · MEZCLA: rider de volumen (voz y leads), secciones (con kick = drop, sin kick =
// intro/break) con ajustes propios, ganancia de salida para el headroom del mix bus (picos cerca de
// -6 dBFS) y A/B con loudness igualado (compara el proceso contra el original al mismo volumen, así
// "más fuerte" no engaña al oído).

#include "ModuleBase.h"
#include "../Dsp/Dynamics.h"

namespace satelite
{
class MixModule
{
public:
    enum Section { kSecNone = 0, kSecDrop, kSecBreak };

    static void addParams (Layout& l)
    {
        using namespace params;
        addBool (l, "rd_on", "Rider de volumen", false);
        addFloat (l, "rd_target", "Rider objetivo", -6.0f, 6.0f, 0.0f, "dB");
        addFloat (l, "rd_range", "Rider rango", 0.0f, 12.0f, 4.0f, "dB");
        addFloat (l, "rd_speed", "Rider velocidad", 50.0f, 2000.0f, 400.0f, "ms", 400.0f, 0);

        addBool (l, "sec_on", "Secciones", false);
        addFloat (l, "sec_drop", "Volumen en el drop", -12.0f, 12.0f, 0.0f, "dB");
        addFloat (l, "sec_break", "Volumen en el break", -12.0f, 12.0f, 0.0f, "dB");
        addFloat (l, "sec_space", "Espacio extra en el break", -12.0f, 12.0f, 0.0f, "dB");

        addFloat (l, "out_gain", "Salida", -24.0f, 12.0f, 0.0f, "dB");
        addBool (l, "ab", "A/B: escuchar el original", false);
        addBool (l, "ref_on", "Referencia por sidechain", false);
    }

    void attach (juce::AudioProcessorValueTreeState& s)
    {
        rdOn.attach (s, "rd_on"); rdTarget.attach (s, "rd_target"); rdRange.attach (s, "rd_range"); rdSpeed.attach (s, "rd_speed");
        secOn.attach (s, "sec_on"); secDrop.attach (s, "sec_drop"); secBreak.attach (s, "sec_break"); secSpace.attach (s, "sec_space");
        outGain.attach (s, "out_gain"); ab.attach (s, "ab");
    }

    void prepare (double sampleRate, int maxBlock)
    {
        sr = sampleRate;
        for (auto& d : dry) d.assign ((size_t) juce::jmax (1, maxBlock), 0.0f);
        shortCoef = std::exp (-1.0 / (0.3 * sr));
        longCoef = std::exp (-1.0 / (8.0 * sr));
        shortPow = 0.0; longDb = -100.0; rideDb = 0.0; rdAmt = 0.0;
        hp[0].clear(); hp[1].clear();
        const auto c = dsp::design::highpass (120.0, 0.7071, sr);
        hp[0].c = hp[1].c = c;
        gainSmooth = 1.0 - std::exp (-1.0 / (0.3 * sr));
        fade = 1.0 - std::exp (-1.0 / (0.02 * sr));
        outNowDb = outGain(); secNowDb = sectionTargetDb();
        outSmooth = 1.0 - std::exp (-1.0 / (0.03 * sr));
        abAmt = ab.on() ? 1.0 : 0.0;
        prePeak.store (0.0f);
    }

    void resetMeasurement() { prePeak.store (0.0f); }

    // copia del original (antes del trim), para el A/B
    void storeDry (const float* const* x, int numCh, int n)
    {
        dryOk = n <= (int) dry[0].size();
        if (! dryOk) return;
        for (int c = 0; c < 2; ++c) std::copy (x[juce::jmin (c, numCh - 1)], x[juce::jmin (c, numCh - 1)] + n, dry[(size_t) c].begin());
    }

    // ---------------------------------------------------------------- rider
    // Lleva el nivel de corto plazo (300 ms, sin graves) hacia el promedio largo (8 s) de la propia pista.
    // En las pausas no sube nada (no levanta ruido ni respiraciones).
    void processRider (float* const* x, int numCh, int n)
    {
        const double target = rdOn.on() ? 1.0 : 0.0;
        if (target == 0.0 && rdAmt < 1.0e-4) { rdAmt = 0.0; riderNow.store (0.0f); return; }
        const double range = rdRange(), offs = rdTarget();
        const double speed = std::exp (-1.0 / (juce::jmax (20.0f, rdSpeed()) * 0.001 * sr));
        for (int i = 0; i < n; ++i)
        {
            rdAmt += fade * (target - rdAmt);
            double p = 0.0;
            for (int c = 0; c < numCh && c < 2; ++c) { const double v = hp[(size_t) c].process (x[c][i]); p = std::fmax (p, v * v); }
            shortPow = p + shortCoef * (shortPow - p);
            const double sDb = 10.0 * std::log10 (shortPow + 1.0e-20);
            if (sDb > -60.0)
            {
                if (longDb < -90.0) longDb = sDb;
                longDb = sDb + longCoef * (longDb - sDb);
            }
            double want = rideDb;
            if (sDb > -60.0 && sDb > longDb - 18.0)   // pausa o cola: mantiene la ganancia
                want = juce::jlimit (-range, range, longDb + offs - sDb);
            rideDb = want + speed * (rideDb - want);
            const float g = (float) dsp::dbToLin (rideDb * rdAmt);
            for (int c = 0; c < numCh; ++c) x[c][i] *= g;
        }
        riderNow.store ((float) (rideDb * rdAmt));
    }

    // ---------------------------------------------------------------- salida, secciones y A/B
    double sectionTargetDb() const
    {
        if (! secOn.on()) return 0.0;
        const int s = section.load();
        return s == kSecDrop ? (double) secDrop() : s == kSecBreak ? (double) secBreak() : 0.0;
    }

    void processOut (float* const* x, int numCh, int n)
    {
        // pico antes de la salida (para el headroom del mix bus)
        float pk = prePeak.load();
        for (int c = 0; c < numCh; ++c) for (int i = 0; i < n; ++i) pk = std::fmax (pk, std::fabs (x[c][i]));
        prePeak.store (pk);

        // salida: 30 ms (perilla); sección: 300 ms (el cambio de drop a break se siente como un fader)
        const double oT = outGain(), sT = sectionTargetDb();
        if (std::fabs (oT - outNowDb) > 1.0e-4 || std::fabs (sT - secNowDb) > 1.0e-4)
        {
            for (int i = 0; i < n; ++i)
            {
                outNowDb += outSmooth * (oT - outNowDb);
                secNowDb += gainSmooth * (sT - secNowDb);
                const float g = (float) dsp::dbToLin (outNowDb + secNowDb);
                for (int c = 0; c < numCh; ++c) x[c][i] *= g;
            }
        }
        else
        {
            outNowDb = oT; secNowDb = sT;
            if (std::fabs (oT + sT) > 1.0e-6)
                for (int c = 0; c < numCh; ++c) juce::FloatVectorOperations::multiply (x[c], (float) dsp::dbToLin (oT + sT), n);
        }
        sectionGainNow.store ((float) secNowDb);

        // A/B: el original, con el loudness igualado al procesado
        const double abT = ab.on() ? 1.0 : 0.0;
        if ((abT > 0.0 || abAmt > 1.0e-4) && dryOk)
        {
            const double m = dsp::dbToLin (abMatchDb.load());
            for (int i = 0; i < n; ++i)
            {
                abAmt += fade * (abT - abAmt);
                for (int c = 0; c < numCh; ++c)
                    x[c][i] = (float) (x[c][i] + abAmt * (dry[(size_t) c][(size_t) i] * m - x[c][i]));
            }
        }
        else abAmt = abT;
    }

    // ---------------------------------------------------------------- automático
    static Changes autoSettings (const AutoContext& c, const MixModule& self)
    {
        Changes ch;
        const int t = c.type;
        const bool ride = t == kVoz || t == kLead;
        ch.push_back ({ "rd_on", ride ? 1.0f : 0.0f });
        if (ride)
        {
            ch.push_back ({ "rd_target", 0.0f });
            ch.push_back ({ "rd_range", t == kVoz ? 4.0f : 3.0f });
            ch.push_back ({ "rd_speed", t == kVoz ? 300.0f : 500.0f });
        }
        // en los breaks, voz, leads, pads y FX se abren un poco más (más espacio cuando no está el kick)
        const bool space = t == kVoz || t == kLead || t == kPad || t == kFx;
        if (space)
        {
            ch.push_back ({ "sec_on", 1.0f });
            ch.push_back ({ "sec_space", 3.0f });
        }
        // mix bus: picos cerca de -6 dBFS (headroom para el master)
        const float pkDb = (float) dsp::linToDb (self.prePeak.load());
        if (t == kMixBus && pkDb > -80.0f)
            ch.push_back ({ "out_gain", juce::jlimit (-24.0f, 12.0f, -6.0f - pkDb) });
        return ch;
    }

    std::atomic<int> section { kSecNone };          // lo fija el hilo de mensajes (ver la Red)
    std::atomic<float> abMatchDb { 0.0f };          // ganancia para igualar el original al procesado
    std::atomic<float> riderNow { 0.0f }, sectionGainNow { 0.0f };
    std::atomic<float> prePeak { 0.0f };            // pico lineal antes de la salida, desde el último análisis
    float spaceOffsetDb() const { return secOn.on() && section.load() == kSecBreak ? secSpace() : 0.0f; }
    bool abOn() const { return ab.on(); }

private:
    PRef rdOn, rdTarget, rdRange, rdSpeed, secOn, secDrop, secBreak, secSpace, outGain, ab;
    std::array<std::vector<float>, 2> dry;
    std::array<dsp::Biquad, 2> hp {};
    bool dryOk = false;
    double sr = 48000.0, shortCoef = 0.99, longCoef = 0.999, shortPow = 0.0, longDb = -100.0, rideDb = 0.0, rdAmt = 0.0;
    double gainSmooth = 0.001, outSmooth = 0.01, fade = 0.001, outNowDb = 0.0, secNowDb = 0.0, abAmt = 0.0;
};
} // namespace satelite
