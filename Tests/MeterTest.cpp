// Verificación de la medición contra señales de EBU Tech 3341 / 3342.
// Devuelve 1 si alguna prueba falla (GitHub Actions corta el build).
#include <algorithm>
#include <cstdio>
#include <vector>
#include "../Source/Common/LoudnessMeter.h"
#include "../Source/Common/PeakMeters.h"
#include "../Source/Common/InputStage.h"
#include "../Source/Common/Limiter.h"

namespace
{
int failures = 0;
constexpr double pi = 3.14159265358979323846;

void check (const char* name, double value, double expected, double tolerance)
{
    const bool ok = std::fabs (value - expected) <= tolerance;
    std::printf ("[%s] %-46s %8.2f  (esperado %.2f ± %.2f)\n", ok ? " OK " : "FAIL", name, value, expected, tolerance);
    if (! ok) ++failures;
}

double dbToGain (double db) { return std::pow (10.0, db / 20.0); }

// genera un seno estéreo y lo pasa por el medidor en bloques de 512
void feedSine (orbita::LoudnessMeter& m, double sr, double seconds, double hz, double dbfsL, double dbfsR)
{
    const int n = (int) (seconds * sr);
    std::vector<float> l (512), r (512);
    const double gL = dbfsL <= -200 ? 0.0 : dbToGain (dbfsL), gR = dbfsR <= -200 ? 0.0 : dbToGain (dbfsR);
    static double phase = 0.0;
    for (int done = 0; done < n; done += 512)
    {
        const int len = std::min (512, n - done);
        for (int i = 0; i < len; ++i)
        {
            const double s = std::sin (phase);
            phase += 2.0 * pi * hz / sr;
            l[(size_t) i] = (float) (s * gL);
            r[(size_t) i] = (float) (s * gR);
        }
        const float* ch[2] { l.data(), r.data() };
        m.process (ch, 2, len);
    }
}
} // namespace

int main()
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        std::printf ("\n=== %.0f Hz ===\n", sr);

        // EBU 3341 caso 1: seno 1 kHz estéreo a -23 dBFS -> -23 LUFS (M, S, I)
        {
            orbita::LoudnessMeter m; m.prepare (sr);
            feedSine (m, sr, 20.0, 1000.0, -23.0, -23.0);
            check ("3341-1 integrado -23 dBFS", m.integrated.load(), -23.0, 0.1);
            check ("3341-1 momentaneo", m.momentary.load(), -23.0, 0.1);
            check ("3341-1 corto plazo", m.shortTerm.load(), -23.0, 0.1);
        }
        // EBU 3341 caso 2: -33 dBFS -> -33 LUFS
        {
            orbita::LoudnessMeter m; m.prepare (sr);
            feedSine (m, sr, 20.0, 1000.0, -33.0, -33.0);
            check ("3341-2 integrado -33 dBFS", m.integrated.load(), -33.0, 0.1);
        }
        // EBU 3341 caso 3: 10 s @-36, 60 s @-23, 10 s @-36 -> -23 LUFS (gating relativo)
        {
            orbita::LoudnessMeter m; m.prepare (sr);
            feedSine (m, sr, 10.0, 1000.0, -36.0, -36.0);
            feedSine (m, sr, 60.0, 1000.0, -23.0, -23.0);
            feedSine (m, sr, 10.0, 1000.0, -36.0, -36.0);
            check ("3341-3 gating relativo", m.integrated.load(), -23.0, 0.1);
        }
        // EBU 3341 caso 5: 20 s @-26, 20.1 s @-20, 20 s @-26 -> -23 LUFS
        {
            orbita::LoudnessMeter m; m.prepare (sr);
            feedSine (m, sr, 20.0, 1000.0, -26.0, -26.0);
            feedSine (m, sr, 20.1, 1000.0, -20.0, -20.0);
            feedSine (m, sr, 20.0, 1000.0, -26.0, -26.0);
            check ("3341-5 integrado", m.integrated.load(), -23.0, 0.1);
        }
        // Mono a 0 dBFS solo en L -> -3.01 LUFS
        {
            orbita::LoudnessMeter m; m.prepare (sr);
            feedSine (m, sr, 10.0, 997.0, 0.0, -300.0);
            check ("seno 0 dBFS solo L", m.integrated.load(), -3.01, 0.1);
        }
        // EBU 3342 caso 1: 20 s @-20 + 20 s @-30 -> LRA 10 LU
        {
            orbita::LoudnessMeter m; m.prepare (sr);
            feedSine (m, sr, 20.0, 1000.0, -20.0, -20.0);
            feedSine (m, sr, 20.0, 1000.0, -30.0, -30.0);
            check ("3342-1 LRA", m.lra.load(), 10.0, 1.0);
        }
        // EBU 3342 caso 2: 20 s @-20 + 20 s @-15 -> LRA 5 LU
        {
            orbita::LoudnessMeter m; m.prepare (sr);
            feedSine (m, sr, 20.0, 1000.0, -20.0, -20.0);
            feedSine (m, sr, 20.0, 1000.0, -15.0, -15.0);
            check ("3342-2 LRA", m.lra.load(), 5.0, 1.0);
        }

        // True peak: seno a fs/4 con fase 45° -> muestras a -3.01 dBFS, pico real 0 dBTP
        {
            orbita::TruePeakMeter tp;
            tp.reset();
            const int n = (int) sr;
            std::vector<float> l ((size_t) n), r ((size_t) n);
            for (int i = 0; i < n; ++i)
                l[(size_t) i] = r[(size_t) i] = (float) std::sin (pi / 2.0 * i + pi / 4.0);
            const float* ch[2] { l.data(), r.data() };
            tp.process (ch, 2, n);
            check ("sample peak fs/4", tp.samplePeakDb(), -3.01, 0.05);
            check ("true peak fs/4 (inter-sample)", tp.truePeakDb(), 0.0, 0.3);
        }
    }

    // Correlación
    {
        orbita::CorrelationMeter c; c.prepare (48000.0);
        std::vector<float> l (48000), r (48000), inv (48000);
        for (int i = 0; i < 48000; ++i)
        {
            l[(size_t) i] = r[(size_t) i] = (float) std::sin (2.0 * pi * 440.0 * i / 48000.0);
            inv[(size_t) i] = -l[(size_t) i];
        }
        c.process (l.data(), r.data(), 48000);
        check ("correlacion L=R", c.value.load(), 1.0, 0.01);
        c.prepare (48000.0);
        c.process (l.data(), inv.data(), 48000);
        check ("correlacion L=-R", c.value.load(), -1.0, 0.01);
    }


    // ===== Etapa de entrada =====
    {
        std::printf ("\n=== Etapa de entrada ===\n");
        const double sr = 48000.0;
        auto rmsDb = [] (const std::vector<float>& v, size_t from)
        {
            double e = 0.0;
            for (size_t i = from; i < v.size(); ++i) e += (double) v[i] * v[i];
            return 10.0 * std::log10 (e / (double) (v.size() - from) + 1e-30);
        };
        auto runSine = [&] (orbita::InputStage::Settings s, double hz, double amp, double dc, std::vector<float>& l, std::vector<float>& r)
        {
            orbita::InputStage st; st.prepare (sr); st.setSettings (s);
            const int n = (int) (2.0 * sr);
            l.assign ((size_t) n, 0.0f); r.assign ((size_t) n, 0.0f);
            for (int i = 0; i < n; ++i)
                l[(size_t) i] = r[(size_t) i] = (float) (amp * std::sin (2.0 * pi * hz * i / sr) + dc);
            for (int done = 0; done < n; done += 512)
            {
                float* ch[2] { l.data() + done, r.data() + done };
                st.process (ch, 2, std::min (512, n - done));
            }
        };
        std::vector<float> l, r;
        orbita::InputStage::Settings s;

        s.subsonic = false;
        runSine (s, 1000.0, 0.0, 0.5, l, r);
        check ("DC 0.5 removido (residuo < -60 dBFS)", rmsDb (l, l.size() / 2) < -60.0 ? 1.0 : 0.0, 1.0, 0.0);

        s = {}; s.subFreq = 25.0f; s.subOrder = 4;
        runSine (s, 10.0, 0.5, 0.0, l, r);
        const double ref10 = 20.0 * std::log10 (0.5 / std::sqrt (2.0));
        check ("subsonico 25 Hz/24 dB: 10 Hz atenuado (dB)", rmsDb (l, l.size() / 2) - ref10, -32.0, 3.0);
        runSine (s, 1000.0, 0.5, 0.0, l, r);
        check ("subsonico: 1 kHz intacto (dB)", rmsDb (l, l.size() / 2) - ref10, 0.0, 0.05);

        s = {}; s.subsonic = false; s.gainDb = -6.0f; s.invertR = true; s.balance = 0.5f;
        runSine (s, 1000.0, 0.5, 0.0, l, r);
        check ("ganancia -6 dB + balance 50% a la derecha (L)", rmsDb (l, l.size() / 2) - ref10, -6.0 - 6.02, 0.1);
        check ("ganancia -6 dB (R)", rmsDb (r, r.size() / 2) - ref10, -6.0, 0.1);
        const size_t mid = l.size() / 2 + 3;
        check ("polaridad R invertida", (l[mid] * r[mid] < 0.0f) ? 1.0 : 0.0, 1.0, 0.0);
    }

    // ===== Limitador =====
    {
        std::printf ("\n=== Limitador lookahead ===\n");
        const double sr = 192000.0;
        orbita::LookaheadLimiter lim;
        lim.prepare (sr, 288, 2048);
        lim.setParams (0.5f, 50.0f);

        const int n = (int) sr;
        std::vector<float> l ((size_t) n), r ((size_t) n);
        unsigned seed = 1;
        auto rnd = [&seed] { seed = seed * 1664525u + 1013904223u; return (float) (seed >> 8) / 16777216.0f; };
        for (int i = 0; i < n; ++i)
        {
            // seno fuerte + impulsos aleatorios de hasta +12 dB sobre el techo
            float v = (float) (1.2 * std::sin (2.0 * pi * 60.0 * i / sr));
            if (rnd() < 0.0005f) v += (rnd() * 2.0f - 1.0f) * 2.0f;
            l[(size_t) i] = v;
            r[(size_t) i] = v * 0.8f;
        }
        const std::vector<float> orig = l;
        float maxOut = 0.0f, maxGr = 0.0f;
        for (int done = 0; done < n; done += 1024)
        {
            const int len = std::min (1024, n - done);
            maxGr = std::max (maxGr, lim.process (l.data() + done, r.data() + done, len, true));
        }
        for (int i = 0; i < n; ++i) maxOut = std::max ({ maxOut, std::fabs (l[(size_t) i]), std::fabs (r[(size_t) i]) });
        check ("limitador: pico de salida <= techo 0.5", maxOut <= 0.5f + 1e-6f ? 1.0 : 0.0, 1.0, 0.0);
        check ("limitador: latencia (muestras)", lim.getLatency(), 288.0, 0.0);
        check ("limitador: reduccion maxima > 6 dB", maxGr > 6.0f ? 1.0 : 0.0, 1.0, 0.0);

        // señal por debajo del techo: sale idéntica (retrasada)
        orbita::LookaheadLimiter lim2;
        lim2.prepare (sr, 288, 2048);
        lim2.setParams (0.5f, 50.0f);
        std::vector<float> q ((size_t) 4096);
        for (int i = 0; i < 4096; ++i) q[(size_t) i] = (float) (0.3 * std::sin (2.0 * pi * 1000.0 * i / sr));
        const std::vector<float> qo = q;
        lim2.process (q.data(), q.data(), 4096, true);
        double err = 0.0;
        for (int i = 288; i < 4096; ++i) err = std::max (err, (double) std::fabs (q[(size_t) i] - qo[(size_t) (i - 288)]));
        check ("limitador: transparente bajo el techo", err, 0.0, 1e-6);

        check ("clipper soft: 0.3 intacto", orbita::Clipper::soft (0.3f, 1.0f), 0.3, 1e-6);
        check ("clipper soft: 5.0 -> < umbral", orbita::Clipper::soft (5.0f, 1.0f) <= 1.0f ? 1.0 : 0.0, 1.0, 0.0);
    }

    // ===== Etapa de true peak =====
    {
        std::printf ("\n=== Etapa de true peak ===\n");
        const double sr = 48000.0;
        orbita::TruePeakStage st;
        st.prepare (sr, 512);
        const int n = (int) (4.0 * sr);
        std::vector<float> l ((size_t) n), r ((size_t) n);
        unsigned seed = 7;
        auto rnd = [&seed] { seed = seed * 1664525u + 1013904223u; return (float) (seed >> 8) / 16777216.0f * 2.0f - 1.0f; };
        for (int i = 0; i < n; ++i)
        {
            // agudos fuertes (muchos picos entre muestras) + seno de 11 kHz
            l[(size_t) i] = 1.5f * rnd() + (float) std::sin (2.0 * pi * 11000.0 * i / sr);
            r[(size_t) i] = 1.5f * rnd();
        }
        const float ceil = (float) dbToGain (-1.05);
        for (int done = 0; done < n; done += 512)
            st.process (l.data() + done, r.data() + done, std::min (512, n - done), ceil, true);
        orbita::TruePeakMeter m;
        const float* ch[2] { l.data(), r.data() };
        m.process (ch, 2, n);
        check ("true peak de salida <= -1.0 dBTP", m.truePeakDb() <= -1.0f ? 1.0 : 0.0, 1.0, 0.0);
        std::printf ("       (medido %.2f dBTP, latencia %d)\n", m.truePeakDb(), st.getLatency());
    }
    std::printf ("\n%s (%d fallas)\n", failures == 0 ? "TODO OK" : "HAY FALLAS", failures);
    return failures == 0 ? 0 : 1;
}
