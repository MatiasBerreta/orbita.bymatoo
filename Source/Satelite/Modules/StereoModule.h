#pragma once

// Módulo 7 · ESTÉREO: paneo (ley de balance: el centro queda en 0 dB), ancho M/S (0 = mono,
// 100 % = original, hasta 200 %) y medidor de correlación de entrada y salida.
// Va antes de GRAVES, así el mono de graves corrige lo que el ancho abra abajo.
// Automático: ancho por tipo de pista; si la fuente ya llega con fase dudosa (correlación baja)
// se cierra un poco. Las pistas del mismo tipo (por ejemplo, tres percusiones) se reparten en el
// panorama según su orden en la Red, sin tocar kick, bajo, voz, lead ni clap (siempre al centro).

#include "ModuleBase.h"
#include "../Network.h"

namespace satelite
{
class StereoModule
{
public:
    static void addParams (Layout& l)
    {
        using namespace params;
        addFloat (l, "pan", "Paneo", -100.0f, 100.0f, 0.0f, "%", 0.0f, 0);
        addFloat (l, "width", "Ancho", 0.0f, 200.0f, 100.0f, "%", 0.0f, 0);
    }

    void attach (juce::AudioProcessorValueTreeState& s) { pan.attach (s, "pan"); width.attach (s, "width"); }

    void prepare (double sampleRate, int)
    {
        sr = sampleRate;
        smooth = 1.0 - std::exp (-1.0 / (0.02 * sr));
        panNow = pan() / 100.0; widthNow = width() / 100.0;
        corrCoef = std::exp (-1.0 / (0.3 * sr));
        lr[0] = lr[1] = 0.0; ll[0] = ll[1] = rr[0] = rr[1] = 1.0e-9;
        longIn = { 0.0, 0.0, 0.0 };
        longCorr.store (1.0f);
    }

    void process (float* const* x, int numCh, int n)
    {
        if (numCh < 2) return;
        const double pT = juce::jlimit (-1.0, 1.0, pan() / 100.0), wT = juce::jlimit (0.0, 2.0, width() / 100.0);
        const bool idle = std::fabs (pT) < 1.0e-6 && std::fabs (wT - 1.0) < 1.0e-6
                          && std::fabs (panNow) < 1.0e-5 && std::fabs (widthNow - 1.0) < 1.0e-5;
        float* L = x[0]; float* R = x[1];
        for (int i = 0; i < n; ++i)
        {
            meter (0, L[i], R[i]);
            if (! idle)
            {
                panNow += smooth * (pT - panNow);
                widthNow += smooth * (wT - widthNow);
                const double m = 0.5 * (L[i] + R[i]), s = 0.5 * (L[i] - R[i]) * widthNow;
                double l = m + s, r = m - s;
                // ley de balance: el lado opuesto baja con coseno, el centro y el lado elegido quedan en 0 dB
                const double a = std::fabs (panNow) * juce::MathConstants<double>::halfPi;
                if (panNow > 0.0) l *= std::cos (a); else r *= std::cos (a);
                L[i] = (float) l; R[i] = (float) r;
            }
            meter (1, L[i], R[i]);
        }
        if (idle) { panNow = pT; widthNow = wT; }
        corrIn.store ((float) (lr[0] / std::sqrt (ll[0] * rr[0])));
        corrOut.store ((float) (lr[1] / std::sqrt (ll[1] * rr[1])));
        // promedio largo de la entrada (para el automático): solo con señal
        if (resetReq.exchange (false)) longIn = { 0.0, 0.0, 0.0 };
        if (ll[0] + rr[0] > 1.0e-6)
        {
            longIn[0] += lr[0]; longIn[1] += ll[0]; longIn[2] += rr[0];
            longCorr.store (longIn[1] * longIn[2] > 1.0e-18 ? (float) (longIn[0] / std::sqrt (longIn[1] * longIn[2])) : 1.0f);
        }
    }

    float longCorrelationIn() const { return longCorr.load(); }
    void resetLearning() { longCorr.store (1.0f); resetReq.store (true); }

    // ---------------------------------------------------------------- automático
    static float widthFor (int t)
    {
        switch (t)
        {
            case kKick: case kBajo: case kVoz: case kClapSnare: case kDrumsKick: case kDrums: case kMixBus: return 100.0f;
            case kLead:    return 110.0f;
            case kHatPerc: return 115.0f;
            case kSynth:   return 120.0f;
            case kPad:     return 130.0f;
            case kFx:      return 140.0f;
            default:       return 100.0f;
        }
    }
    static bool spreads (int t) { return t == kHatPerc || t == kSynth || t == kFx || t == kPad || t == kOtro; }

    static Changes autoSettings (const AutoContext& c, const StereoModule& self, Network* net, int mySlot)
    {
        Changes ch;
        float w = widthFor (c.type);
        const float corr = self.longCorrelationIn();
        if (corr < 0.0f) w = juce::jmin (w, 70.0f);        // fase muy abierta: se cierra
        else if (corr < 0.3f) w = juce::jmin (w, 90.0f);
        ch.push_back ({ "width", w });

        float p = 0.0f;
        if (spreads (c.type) && net != nullptr && mySlot >= 0 && c.level == kCanal)
        {
            // pistas hermanas: mismo tipo, mismo grupo, en orden de la Red
            std::vector<int> sib;
            for (int j : net->usedSlots())
                if (net->slot (j).type.load() == c.type && net->slot (j).level.load() == kCanal && net->slot (j).group.load() == c.group)
                    sib.push_back (j);
            if (sib.size() >= 2)
            {
                const int idx = (int) (std::find (sib.begin(), sib.end(), mySlot) - sib.begin());
                const float spread = c.type == kHatPerc ? 40.0f : 30.0f;   // de -spread a +spread
                p = -spread + 2.0f * spread * (float) idx / (float) (sib.size() - 1);
            }
        }
        ch.push_back ({ "pan", p });
        return ch;
    }

    std::atomic<float> corrIn { 1.0f }, corrOut { 1.0f }, longCorr { 1.0f };
    std::atomic<bool> resetReq { false };

private:
    inline void meter (int k, float l, float r)
    {
        lr[k] = l * (double) r + corrCoef * (lr[k] - l * (double) r);
        ll[k] = l * (double) l + corrCoef * (ll[k] - l * (double) l);
        rr[k] = r * (double) r + corrCoef * (rr[k] - r * (double) r);
    }

    PRef pan, width;
    double sr = 48000.0, smooth = 0.001, panNow = 0.0, widthNow = 1.0, corrCoef = 0.999;
    double lr[2] {}, ll[2] { 1.0e-9, 1.0e-9 }, rr[2] { 1.0e-9, 1.0e-9 };
    std::array<double, 3> longIn {};
};
} // namespace satelite
