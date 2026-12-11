// Verificación de la medición contra señales de EBU Tech 3341 / 3342.
// Devuelve 1 si alguna prueba falla (GitHub Actions corta el build).
#include <algorithm>
#include <cstdio>
#include <vector>
#include "../Source/Common/LoudnessMeter.h"
#include "../Source/Common/PeakMeters.h"
#include "../Source/Common/InputStage.h"
#include "../Source/Common/Limiter.h"
#include "../Source/Common/EqEngine.h"
#include "../Source/Common/ResonanceSuppressor.h"
#include "../Source/Common/Dynamics.h"
#include "../Source/Common/Saturation.h"
#include "../Source/Common/Stereo.h"
#include "../Source/Common/Analyzer.h"
#include "../Source/Common/Output.h"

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

    // ===== EQ =====
    {
        std::printf ("\n=== EQ (SVF, M/S, dinamica) ===\n");
        const double sr = 48000.0;
        auto gainAt = [&] (const std::array<orbita::BandSettings, 6>& bands, double hz, bool useSide)
        {
            orbita::EqEngine e; e.prepare (sr); e.setBands (bands, false);
            const int n = (int) sr;
            std::vector<float> m ((size_t) n), s ((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                const float v = (float) (0.1 * std::sin (2.0 * pi * hz * i / sr));
                m[(size_t) i] = useSide ? 0.0f : v;
                s[(size_t) i] = useSide ? v : 0.0f;
            }
            e.process (m.data(), s.data(), n);
            const auto& o = useSide ? s : m;
            double e2 = 0.0;
            for (int i = n / 2; i < n; ++i) e2 += (double) o[(size_t) i] * o[(size_t) i];
            return 10.0 * std::log10 (e2 / (n / 2)) - 20.0 * std::log10 (0.1 / std::sqrt (2.0));
        };
        std::array<orbita::BandSettings, 6> b {};
        b[2].on = true; b[2].type = orbita::BandType::bell; b[2].freq = 1000.0f; b[2].gainDb = 6.0f; b[2].q = 1.0f;
        check ("campana +6 dB @1k: ganancia en 1 kHz", gainAt (b, 1000.0, false), 6.0, 0.15);
        check ("campana +6 dB @1k: 100 Hz casi intacto", gainAt (b, 100.0, false), 0.0, 0.3);
        check ("curva calculada = medida (700 Hz)", gainAt (b, 700.0, false), orbita::bandMagnitudeDb (b[2], 700.0, sr), 0.15);

        std::array<orbita::BandSettings, 6> sh {};
        sh[0].on = true; sh[0].type = orbita::BandType::lowShelf; sh[0].freq = 100.0f; sh[0].gainDb = -4.0f; sh[0].q = 0.7f;
        check ("shelf graves -4 dB: 30 Hz", gainAt (sh, 30.0, false), -4.0, 0.3);
        check ("shelf graves -4 dB: 3 kHz intacto", gainAt (sh, 3000.0, false), 0.0, 0.1);
        check ("curva shelf calculada = medida (120 Hz)", gainAt (sh, 120.0, false), orbita::bandMagnitudeDb (sh[0], 120.0, sr), 0.15);
        sh[0].type = orbita::BandType::highShelf; sh[0].freq = 10000.0f; sh[0].gainDb = 3.0f;
        check ("shelf aire +3 dB: 18 kHz", gainAt (sh, 18000.0, false), orbita::bandMagnitudeDb (sh[0], 18000.0, sr), 0.15);

        b[2].mode = orbita::BandMode::mid;
        check ("banda solo Mid: el Side no cambia", gainAt (b, 1000.0, true), 0.0, 0.05);

        // dinámica: corta -6 dB solo cuando la banda supera -30 dBFS
        std::array<orbita::BandSettings, 6> d {};
        d[3].on = true; d[3].freq = 3000.0f; d[3].gainDb = -6.0f; d[3].q = 2.0f; d[3].dynamic = true; d[3].thresholdDb = -30.0f;
        check ("dinamica: senal fuerte (-20 dBFS) recortada", gainAt (d, 3000.0, false), -6.0, 0.5);
        auto quiet = [&]
        {
            orbita::EqEngine e; e.prepare (sr); e.setBands (d, false);
            const int n = (int) sr;
            std::vector<float> m ((size_t) n), s ((size_t) n, 0.0f);
            for (int i = 0; i < n; ++i) m[(size_t) i] = (float) (0.003 * std::sin (2.0 * pi * 3000.0 * i / sr));
            e.process (m.data(), s.data(), n);
            double e2 = 0.0;
            for (int i = n / 2; i < n; ++i) e2 += (double) m[(size_t) i] * m[(size_t) i];
            return 10.0 * std::log10 (e2 / (n / 2)) - 20.0 * std::log10 (0.003 / std::sqrt (2.0));
        };
        check ("dinamica: senal baja (-50 dBFS) intacta", quiet(), 0.0, 0.2);
    }

    // ===== Supresor de resonancias =====
    {
        std::printf ("\n=== Supresor de resonancias ===\n");
        const double sr = 48000.0;
        unsigned seed = 11;
        auto rnd = [&seed] { seed = seed * 1664525u + 1013904223u; return (float) (seed >> 8) / 16777216.0f * 2.0f - 1.0f; };
        const int n = 3 * (int) sr;
        auto run = [&] (bool on, float resoAmp, std::vector<float>& outL, std::vector<float>& inL)
        {
            orbita::ResonanceSuppressor rs; rs.prepare (sr); rs.setParams (on, 8.0f, 6.0f);
            seed = 11;
            outL.resize ((size_t) n); inL.resize ((size_t) n);
            std::vector<float> r ((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                const float v = 0.1f * rnd() + resoAmp * (float) std::sin (2.0 * pi * 2500.0 * i / sr);
                inL[(size_t) i] = outL[(size_t) i] = r[(size_t) i] = v;
            }
            for (int done = 0; done < n; done += 512)
                rs.process (outL.data() + done, r.data() + done, std::min (512, n - done));
            return rs.getLatency();
        };
        std::vector<float> o, in;
        const int lat = run (false, 0.0f, o, in);
        double err = 0.0;
        for (int i = n / 2; i < n; ++i) err = std::max (err, (double) std::fabs (o[(size_t) i] - in[(size_t) (i - lat)]));
        check ("apagado: reconstruccion exacta (error max)", err, 0.0, 1.0e-4);

        // con resonancia fuerte a 2,5 kHz: se atenúa el tono, el ruido casi no cambia
        run (true, 0.2f, o, in);
        auto toneDb = [&] (const std::vector<float>& x, int offset)
        {
            double re = 0.0, im = 0.0;
            for (int i = n / 2; i < n - lat; ++i)
            {
                const double ph = 2.0 * pi * 2500.0 * (i - offset) / sr;
                re += x[(size_t) i] * std::cos (ph); im += x[(size_t) i] * std::sin (ph);
            }
            return 20.0 * std::log10 (std::sqrt (re * re + im * im) + 1e-12);
        };
        const double cutTone = toneDb (o, lat) - toneDb (in, 0);
        check ("resonancia 2,5 kHz atenuada (dB, entre -8 y -2)", (cutTone < -2.0 && cutTone > -8.5) ? 1.0 : 0.0, 1.0, 0.0);
        std::printf ("       (tono: %.2f dB)\n", cutTone);

        run (true, 0.0f, o, in);
        double eo = 0.0, ei = 0.0;
        for (int i = n / 2; i < n - lat; ++i) { eo += (double) o[(size_t) (i + lat)] * o[(size_t) (i + lat)]; ei += (double) in[(size_t) i] * in[(size_t) i]; }
        check ("ruido sin resonancias: nivel casi igual (dB)", 10.0 * std::log10 (eo / ei), 0.0, 1.0);
    }

    // ===== Dinámica =====
    {
        std::printf ("\n=== Dinamica ===\n");
        const double sr = 48000.0;
        // corre el motor con un seno (o ruido) y devuelve la ganancia (dB) en régimen, comparando con el dry retrasado
        auto runDyn = [&] (const orbita::DynamicsSettings& s, double hz, double peakDb, double& errOut)
        {
            orbita::DynamicsEngine e; e.prepare (sr); e.setSettings (s);
            const int n = 4 * (int) sr, lat = e.getLatency();
            std::vector<float> l ((size_t) n), r ((size_t) n);
            const double a = orbita::dbToGain (peakDb);
            for (int i = 0; i < n; ++i) l[(size_t) i] = r[(size_t) i] = (float) (a * std::sin (2.0 * pi * hz * i / sr));
            const std::vector<float> in = l;
            for (int done = 0; done < n; done += 512) e.process (l.data() + done, r.data() + done, std::min (512, n - done));
            double eo = 0.0, ei = 0.0, err = 0.0;
            for (int i = n / 2; i < n; ++i)
            {
                eo += (double) l[(size_t) i] * l[(size_t) i];
                ei += (double) in[(size_t) (i - lat)] * in[(size_t) (i - lat)];
                err = std::max (err, (double) std::fabs (l[(size_t) i] - in[(size_t) (i - lat)]));
            }
            errOut = err;
            return 10.0 * std::log10 (eo / ei);
        };
        double err = 0.0;
        orbita::DynamicsSettings s;
        s.numBands = 5;
        runDyn (s, 1000.0, -10.0, err);
        check ("multibanda apagada: reconstruccion exacta", err, 0.0, 2.0e-4);
        runDyn (s, 90.0, -10.0, err);
        check ("crossover: reconstruccion en 90 Hz (cerca del corte)", err, 0.0, 2.0e-4);

        s = {}; s.glueOn = true; s.glue.threshold = -20.0f; s.glue.ratio = 4.0f; s.glue.attackMs = 5.0f; s.glue.releaseMs = 100.0f;
        check ("glue 4:1, umbral -20, seno -10 dBFS -> -7.5 dB", runDyn (s, 1000.0, -10.0, err), -7.5, 0.4);

        s = {}; s.mbOn = true; s.numBands = 3;
        for (auto& b : s.bands) { b.threshold = -20.0f; b.ratio = 1.0f; b.upwardDb = 6.0f; }
        check ("upward: seno -40 dBFS realzado +4 dB", runDyn (s, 1000.0, -40.0, err), 4.0, 0.4);
        check ("upward: seno -10 dBFS sin cambios", runDyn (s, 1000.0, -10.0, err), 0.0, 0.2);

        s = {}; s.mbOn = true; s.numBands = 3;
        for (auto& b : s.bands) { b.threshold = -20.0f; b.ratio = 2.0f; }
        s.bands[2].ratio = 1.0f;   // la banda de agudos no comprime
        check ("multibanda: comprime solo la banda del seno (200 Hz)", runDyn (s, 200.0, -10.0, err), -5.0, 0.5);
        check ("multibanda: banda sin compresion (6 kHz) intacta", runDyn (s, 6000.0, -10.0, err), 0.0, 0.2);

        s = {}; s.mix = 0.0f; s.glueOn = true; s.glue.threshold = -40.0f; s.glue.ratio = 10.0f;
        runDyn (s, 1000.0, -10.0, err);
        check ("paralelo 0 %: sale el dry alineado", err, 0.0, 1.0e-6);
        {
            // sin multibanda: el crossover sale de la cadena (latencia 0) y la señal pasa intacta
            orbita::DynamicsEngine e; e.prepare (sr); e.setSettings ({}); e.setSplitActive (false);
            std::vector<float> l (4800), r (4800);
            for (int i = 0; i < 4800; ++i) l[(size_t) i] = r[(size_t) i] = (float) (0.3 * std::sin (2.0 * pi * 440.0 * i / sr));
            const std::vector<float> in = l;
            e.process (l.data(), r.data(), 4800);
            double e2 = 0.0;
            for (int i = 0; i < 4800; ++i) e2 = std::max (e2, (double) std::fabs (l[(size_t) i] - in[(size_t) i]));
            check ("multibanda fuera de la cadena: latencia 0", e.getLatency(), 0.0, 0.0);
            check ("multibanda fuera de la cadena: pasa intacta", e2, 0.0, 1.0e-7);
        }

        s = {}; s.deessOn = true; s.deessFreq = 7000.0f; s.deessThr = -30.0f; s.deessRange = 6.0f;
        check ("de-esser: 7 kHz fuerte recortado -6 dB", runDyn (s, 7000.0, -10.0, err), -6.0, 0.6);
        check ("de-esser: 200 Hz intacto", runDyn (s, 200.0, -10.0, err), 0.0, 0.2);

        s = {}; s.transOn = true; s.transAttack = 1.0f; s.transSustain = 0.0f;
        check ("transientes: seno estable sin cambios", runDyn (s, 1000.0, -10.0, err), 0.0, 0.3);
        {
            // ráfagas: el ataque realza el comienzo de cada golpe
            orbita::TransientShaper ts; ts.prepare (sr);
            float maxG = 0.0f;
            for (int i = 0; i < (int) sr; ++i)
            {
                const double t = std::fmod (i / sr, 0.25);
                const float v = (float) (t < 0.1 ? 0.5 * std::sin (2.0 * pi * 200.0 * i / sr) : 0.0);
                maxG = std::max (maxG, ts.tick (v, v, 1.0f, 0.0f));
            }
            check ("transientes: realce de ataque > 3 dB", 20.0 * std::log10 (maxG) > 3.0 ? 1.0 : 0.0, 1.0, 0.0);
        }
    }

    // ===== Saturación =====
    {
        std::printf ("\n=== Saturacion ===\n");
        const double osr = 192000.0;
        // amplitud de una frecuencia (Goertzel sobre un número entero de ciclos aprox.)
        auto tone = [&] (const std::vector<float>& x, int from, int len, double hz, double rate)
        {
            double re = 0.0, im = 0.0;
            for (int i = 0; i < len; ++i)
            {
                const double ph = 2.0 * pi * hz * (from + i) / rate;
                re += x[(size_t) (from + i)] * std::cos (ph);
                im += x[(size_t) (from + i)] * std::sin (ph);
            }
            return 2.0 * std::sqrt (re * re + im * im) / len;
        };
        auto runSat = [&] (const orbita::SatSettings& s, double hz, double amp)
        {
            orbita::Saturator sat; sat.prepare (osr); sat.setSettings (s);
            const int n = (int) osr;
            std::vector<float> l ((size_t) n), r ((size_t) n);
            for (int i = 0; i < n; ++i) l[(size_t) i] = r[(size_t) i] = (float) (amp * std::sin (2.0 * pi * hz * i / osr));
            sat.process (l.data(), r.data(), n);
            return l;
        };
        auto dbRel = [] (double a, double b) { return 20.0 * std::log10 (a / b + 1.0e-12); };
        const int seg = (int) osr / 2;

        orbita::SatSettings s; s.driveDb = 0.0f;
        double worst = 0.0;
        for (double hz : { 60.0, 200.0, 1000.0, 4000.0, 12000.0 })
        {
            auto y = runSat (s, hz, 0.1);
            worst = std::max (worst, std::fabs (dbRel (tone (y, seg, seg, hz, osr), 0.1)));
        }
        check ("saturacion: crossover plano (peor desvio, dB)", worst, 0.0, 0.05);

        s.driveDb = 12.0f;
        auto y = runSat (s, 1000.0, 0.003);
        check ("saturacion: senal baja sin cambio de nivel", dbRel (tone (y, seg, seg, 1000.0, osr), 0.003), 0.0, 0.1);

        y = runSat (s, 1000.0, 0.7);
        const double f1 = tone (y, seg, seg, 1000.0, osr);
        const double tapeH2 = dbRel (tone (y, seg, seg, 2000.0, osr), f1), tapeH3 = dbRel (tone (y, seg, seg, 3000.0, osr), f1);
        std::printf ("       (cinta: H2 %.1f dB, H3 %.1f dB)\n", tapeH2, tapeH3);
        check ("cinta: armonicos impares (H3 > -35 dB)", tapeH3 > -35.0 ? 1.0 : 0.0, 1.0, 0.0);
        check ("cinta: sin pares (H2 < -60 dB)", tapeH2 < -60.0 ? 1.0 : 0.0, 1.0, 0.0);

        s.mode = orbita::SatMode::tube;
        y = runSat (s, 1000.0, 0.7);
        const double tubeH2 = dbRel (tone (y, seg, seg, 2000.0, 1.0 * osr), tone (y, seg, seg, 1000.0, osr));
        std::printf ("       (valvula: H2 %.1f dB)\n", tubeH2);
        check ("valvula: armonicos pares (H2 > -35 dB)", tubeH2 > -35.0 ? 1.0 : 0.0, 1.0, 0.0);

        s.mode = orbita::SatMode::transistor;
        y = runSat (s, 1000.0, 0.7);
        const double trH3 = dbRel (tone (y, seg, seg, 3000.0, osr), tone (y, seg, seg, 1000.0, osr));
        std::printf ("       (transistor: H3 %.1f dB)\n", trH3);
        check ("transistor: impares (H3 > -35 dB)", trH3 > -35.0 ? 1.0 : 0.0, 1.0, 0.0);

        // exciter: drive 0, solo aire -> aparecen armónicos de 5 kHz
        s = {}; s.driveDb = 0.0f;
        auto y0 = runSat (s, 5000.0, 0.3);
        s.excite = 1.0f;
        auto y1 = runSat (s, 5000.0, 0.3);
        const double ex = dbRel (tone (y1, seg, seg, 10000.0, osr), tone (y0, seg, seg, 10000.0, osr) + 1.0e-9);
        check ("exciter: suma armonicos (10 kHz sube > 20 dB)", ex > 20.0 ? 1.0 : 0.0, 1.0, 0.0);
        check ("exciter: fundamental casi igual (dB)", dbRel (tone (y1, seg, seg, 5000.0, osr), tone (y0, seg, seg, 5000.0, osr)), 0.0, 0.5);

        // sub-armónicos: 80 Hz -> aparece 40 Hz
        {
            const double sr = 48000.0;
            orbita::SubHarmonic sh; sh.prepare (sr);
            const int n = 2 * (int) sr;
            std::vector<float> l ((size_t) n), r ((size_t) n);
            for (int i = 0; i < n; ++i) l[(size_t) i] = r[(size_t) i] = (float) (0.5 * std::sin (2.0 * pi * 80.0 * i / sr));
            sh.process (l.data(), r.data(), n, 1.0f);
            const int sg = (int) sr;
            const double rel = dbRel (tone (l, sg, sg, 40.0, sr), tone (l, sg, sg, 80.0, sr));
            std::printf ("       (sub: 40 Hz a %.1f dB del fundamental)\n", rel);
            check ("sub-armonicos: genera la octava de abajo (> -20 dB)", rel > -20.0 ? 1.0 : 0.0, 1.0, 0.0);
        }
    }

    // ===== Estéreo =====
    {
        std::printf ("\n=== Estereo ===\n");
        const double sr = 48000.0;
        // corre el imager con L = a·sin, R = b·sin y devuelve amplitudes de salida (L, R) y correlación
        auto runSt = [&] (const orbita::StereoSettings& s, double hz, double a, double b, double& outL, double& outR, double& corr)
        {
            orbita::StereoImager im; im.prepare (sr); im.setSettings (s);
            const int n = 3 * (int) sr;
            std::vector<float> l ((size_t) n), r ((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                const double x = std::sin (2.0 * pi * hz * i / sr);
                l[(size_t) i] = (float) (a * x); r[(size_t) i] = (float) (b * x);
            }
            im.process (l.data(), r.data(), n);
            double el = 0, er = 0, elr = 0;
            for (int i = 2 * (int) sr; i < n; ++i)
            {
                el += (double) l[(size_t) i] * l[(size_t) i];
                er += (double) r[(size_t) i] * r[(size_t) i];
                elr += (double) l[(size_t) i] * r[(size_t) i];
            }
            const int len = (int) sr;
            outL = std::sqrt (2.0 * el / len); outR = std::sqrt (2.0 * er / len);
            corr = elr / std::sqrt (el * er + 1.0e-20);
        };
        double oL, oR, c;
        orbita::StereoSettings s; s.monoBass = false;
        double worst = 0.0;
        for (double hz : { 60.0, 120.0, 1000.0, 4000.0, 12000.0 })
        {
            runSt (s, hz, 1.0, 0.0, oL, oR, c);   // solo L: debe seguir solo en L
            worst = std::max ({ worst, std::fabs (20.0 * std::log10 (oL)), oR > 1.0e-3 ? 60.0 + 20.0 * std::log10 (oR) : 0.0 });
        }
        check ("estereo 100 %: transparente (peor desvio, dB)", worst, 0.0, 0.05);

        s.monoBass = true;
        runSt (s, 50.0, 0.5, -0.5, oL, oR, c);
        check ("graves mono: side de 50 Hz anulado (dB)", 20.0 * std::log10 (oL + 1.0e-9) < -30.0 ? 1.0 : 0.0, 1.0, 0.0);
        runSt (s, 1000.0, 0.5, -0.5, oL, oR, c);
        check ("graves mono: side de 1 kHz intacto (dB)", 20.0 * std::log10 (oL / 0.5), 0.0, 0.1);

        s = {}; s.monoBass = false; s.width = { 1.0f, 1.0f, 2.0f };
        runSt (s, 10000.0, 1.0, 0.0, oL, oR, c);
        check ("ancho agudos 200 %: L = M + 2S (dB)", 20.0 * std::log10 (oL), 20.0 * std::log10 (1.5), 0.1);

        s = {}; s.monoBass = false; s.corrFix = true; s.corrMin = 0.0f;
        {
            // M y S no correlacionados (frecuencias distintas), side 3 veces más fuerte: correlación -0.8
            orbita::StereoImager im; im.prepare (sr); im.setSettings (s);
            const int n = 3 * (int) sr;
            std::vector<float> l ((size_t) n), r ((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                const double m = 0.25 * std::sin (2.0 * pi * 1000.0 * i / sr), sd = 0.75 * std::sin (2.0 * pi * 1370.0 * i / sr);
                l[(size_t) i] = (float) (m + sd); r[(size_t) i] = (float) (m - sd);
            }
            im.process (l.data(), r.data(), n);
            double el = 0, er = 0, elr = 0;
            for (int i = 2 * (int) sr; i < n; ++i)
            {
                el += (double) l[(size_t) i] * l[(size_t) i];
                er += (double) r[(size_t) i] * r[(size_t) i];
                elr += (double) l[(size_t) i] * r[(size_t) i];
            }
            check ("correccion de correlacion: de -0.8 sube a 0", elr / std::sqrt (el * er), 0.0, 0.06);
        }
        runSt (s, 1000.0, 1.0, 0.8, oL, oR, c);
        check ("correccion de correlacion: no toca senal sana (dB)", 20.0 * std::log10 (oL), 0.0, 0.05);
    }

    // ===== Análisis =====
    {
        std::printf ("\n=== Analisis ===\n");
        const double sr = 48000.0;
        orbita::TrackAnalyzer an; an.prepare (sr); an.enabled.store (true);
        // 60 s: fuerte / suave / fuerte / suave (ruido blanco), en bloques de 512
        unsigned int seed = 12345;
        auto rnd = [&seed] { seed = seed * 1664525u + 1013904223u; return (float) ((seed >> 8) * (1.0 / 16777216.0) * 2.0 - 1.0); };
        std::vector<float> l (512), r (512);
        for (int blk = 0; blk < (int) (60.0 * sr / 512); ++blk)
        {
            const double t = blk * 512 / sr;
            const float a = (int) (t / 15.0) % 2 == 0 ? 0.5f : 0.06f;
            for (int i = 0; i < 512; ++i) { l[(size_t) i] = a * rnd(); r[(size_t) i] = l[(size_t) i]; }
            an.push (l.data(), r.data(), 512);
            if (blk % 64 == 0) an.pull();
        }
        an.pull();
        const auto res = an.compute();
        check ("analisis: segundos con senal", an.secondsWithSignal(), 60.0, 1.0);
        check ("analisis: drops detectados", res.drops, 2.0, 0.0);
        check ("analisis: breaks detectados", res.breaks, 2.0, 0.0);
        // ruido blanco: +3 dB/oct por banda + 1,5 de inclinación = 4,5 dB/oct -> 6 octavas = 27 dB
        check ("analisis: pendiente de ruido blanco 125 Hz - 8 kHz", res.loudSpectrum[(size_t) 26] - res.loudSpectrum[(size_t) 8], 27.0, 2.0);
        check ("analisis: mono sin side", res.sideRatio, 0.0, 1.0e-6);
    }

    // ===== Salida y monitoreo =====
    {
        std::printf ("\n=== Salida ===\n");
        const double sr = 48000.0;
        const int n = 2 * (int) sr;
        // dither 16 bit sobre silencio: todo múltiplo del LSB, ruido de ~-96 dBFS
        auto runDither = [&] (bool shaping, double& rmsDb, double& lowDb, bool& onGrid)
        {
            orbita::Dither d;
            std::vector<float> l ((size_t) n, 0.0f), r ((size_t) n, 0.0f);
            float* ch[2] { l.data(), r.data() };
            d.process (ch, 2, n, 16, shaping);
            const double lsb = 1.0 / 32768.0;
            // pasabajos de 4 polos a 200 Hz: el ruido con shaping sube 12 dB/oct y un polo solo deja pasar agudos
            double e = 0.0, lp1 = 0.0, lp2 = 0.0, lp3 = 0.0, lp = 0.0, el = 0.0;
            onGrid = true;
            const double a = 1.0 - std::exp (-2.0 * pi * 200.0 / sr);
            for (int i = 0; i < n; ++i)
            {
                const double x = l[(size_t) i];
                e += x * x;
                lp1 += a * (x - lp1); lp2 += a * (lp1 - lp2); lp3 += a * (lp2 - lp3); lp += a * (lp3 - lp);
                el += lp * lp;
                const double k = x / lsb;
                if (std::fabs (k - std::round (k)) > 1.0e-3) onGrid = false;
            }
            rmsDb = 10.0 * std::log10 (e / n);
            lowDb = 10.0 * std::log10 (el / n + 1.0e-30);
        };
        double rms, low, rmsS, lowS;
        bool grid, gridS;
        runDither (false, rms, low, grid);
        runDither (true, rmsS, lowS, gridS);
        std::printf ("       (dither: %.1f dBFS, graves %.1f | shaping: %.1f dBFS, graves %.1f)\n", rms, low, rmsS, lowS);
        check ("dither 16 bit: valores en la grilla del LSB", grid && gridS ? 1.0 : 0.0, 1.0, 0.0);
        check ("dither 16 bit TPDF: nivel de ruido (dBFS)", rms, -96.3, 1.0);
        check ("noise shaping: menos ruido en graves (> 10 dB)", low - lowS > 10.0 ? 1.0 : 0.0, 1.0, 0.0);

        // monitoreo
        auto runMon = [&] (int mode, int solo, int sim, int codec, double hz, double a, double b, double& oL, double& oR)
        {
            orbita::Monitor m; m.prepare (sr);
            std::vector<float> l ((size_t) n), r ((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                const double x = std::sin (2.0 * pi * hz * i / sr);
                l[(size_t) i] = (float) (a * x); r[(size_t) i] = (float) (b * x);
            }
            m.process (l.data(), r.data(), n, mode, solo, sim, codec);
            double el = 0, er = 0;
            for (int i = n / 2; i < n; ++i) { el += (double) l[(size_t) i] * l[(size_t) i]; er += (double) r[(size_t) i] * r[(size_t) i]; }
            oL = std::sqrt (4.0 * el / n); oR = std::sqrt (4.0 * er / n);
        };
        double oL, oR;
        runMon (orbita::Monitor::side, 0, 0, 0, 1000.0, 0.5, 0.5, oL, oR);
        check ("monitor side: senal mono desaparece", oL < 1.0e-6 ? 1.0 : 0.0, 1.0, 0.0);
        runMon (orbita::Monitor::mono, 0, 0, 0, 1000.0, 1.0, 0.0, oL, oR);
        check ("monitor mono: L sola -> -6 dB en ambos", 20.0 * std::log10 (oR), -6.02, 0.05);
        runMon (0, orbita::Monitor::lows, 0, 0, 5000.0, 0.5, 0.5, oL, oR);
        check ("solo graves: 5 kHz eliminado (< -40 dB)", 20.0 * std::log10 (oL / 0.5 + 1.0e-9) < -40.0 ? 1.0 : 0.0, 1.0, 0.0);
        runMon (0, 0, orbita::Monitor::phone, 0, 80.0, 0.5, 0.5, oL, oR);
        check ("simulador celular: 80 Hz casi inaudible (< -25 dB)", 20.0 * std::log10 (oL / 0.5 + 1.0e-9) < -25.0 ? 1.0 : 0.0, 1.0, 0.0);
        runMon (0, 0, 0, orbita::Monitor::mp3, 18000.0, 0.5, 0.5, oL, oR);
        check ("codec MP3 simulado: corta 18 kHz (< -6 dB)", 20.0 * std::log10 (oL / 0.5 + 1.0e-9) < -6.0 ? 1.0 : 0.0, 1.0, 0.0);
        runMon (0, 0, 0, orbita::Monitor::mp3, 1000.0, 0.5, 0.5, oL, oR);
        check ("codec MP3 simulado: 1 kHz intacto (dB)", 20.0 * std::log10 (oL / 0.5), 0.0, 0.1);
    }
    std::printf ("\n%s (%d fallas)\n", failures == 0 ? "TODO OK" : "HAY FALLAS", failures);
    return failures == 0 ? 0 : 1;
}
