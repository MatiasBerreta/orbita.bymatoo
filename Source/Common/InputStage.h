#pragma once

// Etapa de entrada: ganancia, remoción de DC, high-pass subsónico Butterworth (12/24/48 dB/oct),
// polaridad por canal y balance L/R. Fase mínima, sin latencia, sin allocations en process().

#include <array>
#include <cmath>

namespace orbita
{
class InputStage
{
public:
    struct Settings
    {
        float gainDb = 0.0f;
        bool dcRemove = true;
        bool subsonic = true;
        float subFreq = 25.0f;
        int subOrder = 4;            // 2, 4 u 8
        bool invertL = false, invertR = false;
        float balance = 0.0f;        // -1 (izquierda) .. +1 (derecha)
    };

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        dcR = std::exp (-2.0 * kPi * 5.0 / sr);
        smoothCoef = 1.0 - std::exp (-1.0 / (0.03 * sr));   // 30 ms
        reset();
        designedFreq = -1.0f;
        designedOrder = -1;
    }

    void reset()
    {
        for (auto& c : dcState) c = {};
        for (auto& ch : sections) for (auto& s : ch) s.clear();
        for (auto& g : curGain) g = targetGainFor (0);
        snapGains = true;
    }

    void setSettings (const Settings& s) { settings = s; }

    // Procesa en el lugar 1 o 2 canales.
    void process (float* const* channels, int numChannels, int numSamples)
    {
        numChannels = numChannels > 2 ? 2 : numChannels;
        if (settings.subsonic && (settings.subFreq != designedFreq || settings.subOrder != designedOrder))
            designSubsonic();

        const int nSec = settings.subOrder / 2;
        for (int ch = 0; ch < numChannels; ++ch)
        {
            float* x = channels[ch];
            const double target = targetGainFor (ch);
            double g = snapGains ? target : curGain[(size_t) ch];
            auto& dc = dcState[(size_t) ch];
            auto& secs = sections[(size_t) ch];

            for (int i = 0; i < numSamples; ++i)
            {
                double v = x[i];
                if (settings.dcRemove)
                {
                    const double y = v - dc.x1 + dcR * dc.y1;
                    dc.x1 = v;
                    dc.y1 = y;
                    v = y;
                }
                if (settings.subsonic)
                    for (int k = 0; k < nSec; ++k)
                        v = secs[(size_t) k].process (v);

                g += smoothCoef * (target - g);
                x[i] = (float) (v * g);
            }
            curGain[(size_t) ch] = g;
        }
        snapGains = false;
    }

private:
    static constexpr double kPi = 3.14159265358979323846;

    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        double process (double x)
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void clear() { z1 = z2 = 0.0; }
    };

    struct DcState { double x1 = 0.0, y1 = 0.0; };

    double targetGainFor (int ch) const
    {
        double g = std::pow (10.0, settings.gainDb / 20.0);
        if (ch == 0 && settings.balance > 0.0f) g *= 1.0 - settings.balance;
        if (ch == 1 && settings.balance < 0.0f) g *= 1.0 + settings.balance;
        if ((ch == 0 && settings.invertL) || (ch == 1 && settings.invertR)) g = -g;
        return g;
    }

    void designSubsonic()
    {
        designedFreq = settings.subFreq;
        designedOrder = settings.subOrder;

        // Q de cada sección Butterworth según el orden
        static constexpr double q2[] { 0.70710678 };
        static constexpr double q4[] { 0.54119610, 1.30656296 };
        static constexpr double q8[] { 0.50979558, 0.60134489, 0.89997622, 2.56291545 };
        const double* qs = designedOrder >= 8 ? q8 : (designedOrder >= 4 ? q4 : q2);
        const int nSec = designedOrder / 2;

        const double K = std::tan (kPi * (double) designedFreq / sr);
        for (int k = 0; k < nSec; ++k)
        {
            const double Q = qs[k];
            const double a0 = 1.0 + K / Q + K * K;
            for (auto& ch : sections)
            {
                auto& b = ch[(size_t) k];
                b.b0 = 1.0 / a0;
                b.b1 = -2.0 / a0;
                b.b2 = 1.0 / a0;
                b.a1 = 2.0 * (K * K - 1.0) / a0;
                b.a2 = (1.0 - K / Q + K * K) / a0;
            }
        }
    }

    double sr = 48000.0, dcR = 0.999, smoothCoef = 0.001;
    Settings settings;
    std::array<DcState, 2> dcState {};
    std::array<std::array<Biquad, 4>, 2> sections {};
    std::array<double, 2> curGain { 1.0, 1.0 };
    bool snapGains = true;
    float designedFreq = -1.0f;
    int designedOrder = -1;
};
} // namespace orbita
