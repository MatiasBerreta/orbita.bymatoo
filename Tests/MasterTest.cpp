// APOGEO · prueba de "primer resultado = buen resultado" con 5 temas sintéticos distintos
// (fuertes y suaves, aplastados y dinámicos, oscuros y brillantes):
//   1. Arranque neutro: con el plugin recién puesto la salida mide igual que la entrada.
//   2. Primer ANALIZAR: gain staging a -6 dBTP, saturación moderada, y desde el primer segundo
//      el limitador y el clipper dentro de los límites, sin pasarse del objetivo.
//   3. Primer pedido a COPILOTO (API simulada): no empuja el volumen de golpe, mide y lo informa.
//   4. Un pedido que distorsiona se deshace solo.
// Corre con un reloj simulado (tiempo de audio), así que es determinista y rápido.
#include "../Source/Apogeo/PluginProcessor.h"

static int failures = 0;
static void check (const juce::String& what, bool ok)
{
    std::printf ("[%s] %s\n", ok ? " OK " : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}

//==============================================================================
// Generador de temas: kick, bajo, hats, pad/lead y voz, con breaks cada 16 s
struct Song
{
    const char* name;
    int style;            // índice de estilo de APOGEO
    float peakDb;         // pico de la mezcla que entra al plugin
    float squash;         // 0 = dinámica; > 0 = mezcla ya aplastada (tanh)
    float kick, bass, hats, pad, voice;
    bool sub808;          // bajo largo tipo 808 en vez de rodante
    bool hardClip;        // la mezcla llega clipeando a 0 dBFS

    // estado
    double sr = 48000.0, kp = 0, bp = 0, pp = 0, vp = 0, vib = 0;
    float hlp = 0, hlp2 = 0, vlp1 = 0, vlp2 = 0;
    juce::Random rng { 11 };
    long long t = 0;
    float gain = 1.0f;

    void raw (float& L, float& R)
    {
        const double pi = juce::MathConstants<double>::pi;
        const double ts = (double) t++ / sr;
        const double beat = 60.0 / (style <= 1 ? 140.0 : (style == 5 ? 75.0 : 126.0));
        const bool brk = std::fmod (ts, 16.0) >= 12.0;   // 4 s de break cada 16 s
        const double inBeat = std::fmod (ts, beat), six = std::fmod (ts, beat / 4.0);
        const int step = (int) (inBeat / (beat / 4.0));

        const double kf = 45.0 + 105.0 * std::exp (-inBeat * 30.0);
        kp += 2.0 * pi * kf / sr;
        const double k = brk ? 0.0 : kick * std::sin (kp) * std::exp (-inBeat * 7.0);

        double b = 0.0;
        if (sub808)
        {
            bp += 2.0 * pi * 41.0 / sr;
            const double env = std::exp (-std::fmod (ts, beat * 2.0) * 1.2);
            b = brk ? 0.0 : bass * std::tanh (1.5 * std::sin (bp)) * env;
        }
        else
        {
            bp += 2.0 * pi * 55.0 / sr;
            const double env = step == 0 ? 0.0 : std::exp (-six * 18.0);
            b = brk ? 0.0 : bass * std::tanh (2.0 * std::sin (bp)) * env;
        }

        const float n = rng.nextFloat() * 2.0f - 1.0f;
        hlp += 0.5f * (n - hlp);
        hlp2 += 0.45f * ((n - hlp) - hlp2);   // hats reales: sin contenido por arriba de ~16 kHz
        const double h = (step == 2 || (style >= 4 && step % 2 == 1)) ? hats * 1.6 * hlp2 * std::exp (-six * 60.0) : 0.0;

        pp += 2.0 * pi * 220.0 / sr;
        const double padL = pad * (std::sin (pp) + 0.5 * std::sin (pp * 1.5 + 0.3) + 0.25 * std::sin (pp * 3.01));
        const double padR = pad * (std::sin (pp * 1.003) + 0.5 * std::sin (pp * 1.497) + 0.25 * std::sin (pp * 2.99));

        // "voz": diente de sierra con vibrato, filtrada (formante simple)
        vib += 2.0 * pi * 5.0 / sr;
        vp += (330.0 + 6.0 * std::sin (vib)) / sr;
        const float saw = (float) (2.0 * (vp - std::floor (vp)) - 1.0);
        vlp1 += 0.12f * (saw - vlp1);
        vlp2 += 0.12f * (vlp1 - vlp2);
        const double v = voice * (vlp1 - 0.6 * vlp2) * (0.6 + 0.4 * std::sin (ts * 1.3));

        double l = k + b + h * 0.8 + padL + v, r = k + b + h + padR + v;
        if (squash > 0.0f) { l = std::tanh (squash * l) / std::tanh (squash); r = std::tanh (squash * r) / std::tanh (squash); }
        L = (float) l; R = (float) r;
    }

    void prepare (double rate)
    {
        sr = rate;
        Song probe = *this;   // primera pasada: medir el pico para dejarlo en peakDb
        float pk = 1.0e-6f;
        for (int i = 0; i < (int) (16.0 * sr); ++i)
        {
            float L, R; probe.raw (L, R);
            pk = std::max (pk, std::max (std::abs (L), std::abs (R)));
        }
        gain = juce::Decibels::decibelsToGain (peakDb) / pk;
        if (hardClip) gain *= 1.6f;   // llega pasada y se recorta a 0 dBFS
    }

    void render (juce::AudioBuffer<float>& buf)
    {
        for (int i = 0; i < buf.getNumSamples(); ++i)
        {
            float L, R; raw (L, R);
            L *= gain; R *= gain;
            if (hardClip) { L = juce::jlimit (-1.0f, 1.0f, L); R = juce::jlimit (-1.0f, 1.0f, R); }
            buf.setSample (0, i, L); buf.setSample (1, i, R);
        }
    }
};

//==============================================================================
struct Rig
{
    std::unique_ptr<ApogeoProcessor> proc = std::make_unique<ApogeoProcessor>();
    double sr = 48000.0, clockMs = 0.0, nextTick = 0.0;
    int block = 512;
    juce::AudioBuffer<float> buf { 2, 512 };
    juce::MidiBuffer midi;

    Rig()
    {
        proc->stopTimerForTest();
        proc->clockForTest = [this] { return clockMs; };
        proc->setPlayConfigDetails (2, 2, sr, block);
        proc->prepareToPlay (sr, block);
    }

    void set (const juce::String& id, float v)
    {
        if (auto* p = proc->apvts.getParameter (id)) p->setValueNotifyingHost (p->convertTo0to1 (v));
    }
    float get (const juce::String& id) const { return proc->apvts.getRawParameterValue (id)->load(); }

    // procesa "seconds" de audio; el temporizador corre cada 250 ms de audio; perBlock se llama después de cada bloque
    void run (Song& s, double seconds, const std::function<void()>& perTick = {})
    {
        const int blocks = (int) (seconds * sr / block);
        for (int b = 0; b < blocks; ++b)
        {
            s.render (buf);
            proc->processBlock (buf, midi);
            clockMs += 1000.0 * block / sr;
            if (clockMs >= nextTick)
            {
                nextTick = clockMs + 250.0;
                proc->tickForTest();
                if (perTick) perTick();
            }
        }
    }
};

static juce::String toolReply (const juce::String& changes)
{
    return R"({"content":[{"type":"text","text":"Listo."},{"type":"tool_use","id":"t1","name":"aplicar_cambios","input":{"explicacion":"Prueba.","cambios":)"
           + changes + R"(}}],"stop_reason":"tool_use"})";
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;

    Song songs[] {
        //  nombre                              estilo pico  squash kick bass hats pad   voz   808    clip
        { "Psy progresivo fuerte y aplastado",  0,     0.0f, 3.0f,  0.9f, 0.5f, 0.2f, 0.06f, 0.0f, false, false },
        { "Psy full-on suave y dinamico",       1,   -12.0f, 0.0f,  0.9f, 0.4f, 0.2f, 0.05f, 0.0f, false, false },
        { "Techno medio",                       2,    -3.0f, 0.8f,  1.0f, 0.3f, 0.3f, 0.04f, 0.0f, false, false },
        { "Pop brillante con voz, muy bajo",    4,   -18.0f, 0.0f,  0.5f, 0.3f, 0.4f, 0.08f, 0.35f, false, false },
        { "Trap con 808, llega clipeando",      5,     0.0f, 0.0f,  0.7f, 0.9f, 0.3f, 0.03f, 0.2f, true,  true },
    };

    std::printf ("\n%-36s %7s %7s %8s %8s %8s %8s %6s\n", "tema", "entrada", "objet.", "salida", "TP", "lim max", "clip max", "sat");
    for (auto& song : songs)
    {
        std::printf ("\n=== %s ===\n", song.name);
        Rig rig;
        song.prepare (rig.sr);

        // 1 · Arranque neutro: la salida mide igual que la entrada (sin limitador, clipper ni saturación)
        rig.run (song, 6.0);
        const float inL = rig.proc->inLoudness.integrated.load(), outL = rig.proc->loudness.integrated.load();
        const float inP = rig.proc->inTruePeak.truePeakDb(), outP = rig.proc->truePeak.truePeakDb();
        check ("arranque neutro: mismo loudness (" + juce::String (inL, 2) + " / " + juce::String (outL, 2) + " LUFS)", std::abs (inL - outL) < 0.15f);
        check ("arranque neutro: mismo pico (" + juce::String (inP, 2) + " / " + juce::String (outP, 2) + " dBTP)", std::abs (inP - outP) < 0.3f);
        check ("arranque neutro: limitador y clipper sin reduccion", rig.proc->grRecentDb.load() < 0.05f && rig.proc->clipRecentDb.load() < 0.05f);
        check ("arranque neutro: saturacion, limitador y clipper apagados", rig.get ("sat_on") < 0.5f && rig.get ("loud_on") < 0.5f && rig.get ("clip_on") < 0.5f);

        // 2 · Primer ANALIZAR (a mitad del tema, como en Ableton)
        rig.set ("style", (float) song.style);
        rig.proc->startAnalysis();
        rig.run (song, 22.0);
        check ("el analisis termino y aplico", rig.proc->analysisState == ApogeoProcessor::AnalysisState::done);
        const float staged = rig.proc->stagedPeakDb;
        check ("gain staging: picos de entrada a -6 dBTP (" + juce::String (staged, 1) + ")", std::abs (staged + 6.0f) < 1.0f);
        check ("saturacion moderada (" + juce::String (rig.get ("sat_drive"), 1) + " dB)", rig.get ("sat_drive") <= ApogeoProcessor::kMaxAutoSatDrive + 0.01f);
        check ("orden: correccion, color y volumen al final", rig.get ("chain_order") < 0.5f);

        float maxLim = 0.0f, maxClip = 0.0f, maxOver = -100.0f, firstLim = 0.0f;
        double t0 = rig.clockMs;
        const float target = rig.proc->getTargetLufs();
        rig.run (song, 30.0, [&]
        {
            const double since = rig.clockMs - t0;
            if (std::fmod (since, 2000.0) < 250.0)
                std::printf ("    t=%4.1fs empuje %5.1f  corto %6.1f  lim %4.1f  clip %4.1f  estado %d\n", since / 1000.0, rig.get ("drive"),
                             rig.proc->loudness.shortTerm.load(), rig.proc->grRecentDb.load(), rig.proc->clipRecentDb.load(), rig.proc->loudAutoState.load());
            if (since < 1000.0) return;   // el primer segundo todavía suena lo de antes
            maxLim = std::max (maxLim, rig.proc->grRecentDb.load());
            maxClip = std::max (maxClip, rig.proc->clipRecentDb.load());
            if (since < 4000.0) firstLim = std::max (firstLim, std::max (rig.proc->grRecentDb.load(), rig.proc->clipRecentDb.load()));
            maxOver = std::max (maxOver, rig.proc->loudness.shortTerm.load() - target);
        });
        const float st = rig.proc->loudness.shortTerm.load(), tp = rig.proc->truePeak.truePeakDb();
        check ("primeros segundos ya limpios (reduccion max " + juce::String (firstLim, 1) + " dB)", firstLim <= ApogeoProcessor::kLimiterMaxDb);
        check ("limitador dentro del limite (" + juce::String (maxLim, 1) + " dB <= 4)", maxLim <= ApogeoProcessor::kLimiterMaxDb + 0.05f);
        check ("clipper dentro del limite (" + juce::String (maxClip, 1) + " dB <= 2.5)", maxClip <= ApogeoProcessor::kClipMaxDb + 0.05f);
        check ("nunca una version exagerada (max " + juce::String (maxOver, 2) + " LU sobre el objetivo)", maxOver <= 1.6f);   // un momento sobre el objetivo sin distorsión es aceptable
        check ("true peak bajo el techo (" + juce::String (tp, 2) + " dBTP)", tp <= -0.9f);
        const bool near = std::abs (st - target) <= 1.5f, held = rig.proc->loudAutoState.load() == 4;
        check ("llega al objetivo o avisa que no llega limpio (" + juce::String (st, 1) + " / " + juce::String (target, 1) + " LUFS)", near || held);
        std::printf ("%-36s %7.1f %7.1f %8.1f %8.2f %8.1f %8.1f %6.1f\n", song.name, inL, target, st, tp, maxLim, maxClip, rig.get ("sat_drive"));

        // 3 · Primer pedido a COPILOTO (API simulada): "más fuerte" -> no empuja de golpe, mide y lo muestra
        if (&song == &songs[0] || &song == &songs[3])
        {
            auto& cp = rig.proc->getCopiloto();
            orbita::copiloto::Settings cs; cs.apiKey = "sk-ant-test";
            cp.setSettingsForTest (cs);
            const float drive0 = rig.get ("drive");
            cp.setTransport ([] (const orbita::copiloto::Settings&, const juce::String&, juce::String& resp, orbita::copiloto::Connection&)
            {
                resp = toolReply (R"([{"instancia":"","parametro":"target","valor":1,"motivo":"mas fuerte"},)"
                                  R"({"instancia":"","parametro":"drive","valor":18,"motivo":"volumen"},)"
                                  R"({"instancia":"","parametro":"sat_drive","valor":12,"motivo":"mas fuerte"},)"
                                  R"({"instancia":"","parametro":"b6_gain","valor":1,"motivo":"aire"}])");
                return 200;
            });
            cp.send (juce::String::fromUTF8 ("m\xc3\xa1s fuerte para club"));
            cp.waitIdle (5000);
            const auto& line = cp.getLines().back();
            bool driveRejected = false;
            for (auto& r : line.rejected) driveRejected = driveRejected || r.id == "drive";
            check ("COPILOTO: con loudness automatico no toca el empuje directo", driveRejected);
            check ("COPILOTO: saturacion con paso maximo de 2 dB (" + juce::String (rig.get ("sat_drive"), 1) + ")", rig.get ("sat_drive") <= ApogeoProcessor::kMaxAutoSatDrive + 2.01f);
            float lim2 = 0.0f, clip2 = 0.0f; t0 = rig.clockMs;
            rig.run (song, 8.0, [&]
            {
                if (rig.clockMs - t0 < 1000.0) return;
                lim2 = std::max (lim2, rig.proc->grRecentDb.load());
                clip2 = std::max (clip2, rig.proc->clipRecentDb.load());
            });
            const auto& l2 = cp.getLines();
            juce::String details;
            for (auto& l : l2) if (l.id == line.id) details = l.details.joinIntoString (" | ");
            std::printf ("  chat: %s\n", details.toRawUTF8());
            check ("COPILOTO: muestra LUFS, true peak, limitador y clipper despues del cambio",
                   details.contains ("LUFS") && details.contains ("true peak") && details.contains ("limitador") && details.contains ("clipper"));
            check ("COPILOTO: el primer pedido queda limpio (limitador " + juce::String (lim2, 1) + ", clipper " + juce::String (clip2, 1) + ")",
                   lim2 <= ApogeoProcessor::kLimiterMaxDb + 0.05f && clip2 <= ApogeoProcessor::kClipMaxDb + 0.05f);
            check ("COPILOTO: el empuje solo lo mueve el loudness automatico, de a poco (" + juce::String (drive0, 1) + " -> " + juce::String (rig.get ("drive"), 1) + ")",
                   rig.get ("drive") - drive0 <= 6.0f);
            cp.onChange = nullptr;
        }
    }

    // 4 · Un cambio de COPILOTO que distorsiona se deshace solo (loudness automático apagado, empuje a mano)
    {
        std::printf ("\n=== COPILOTO: cambio que distorsiona ===\n");
        Song s = songs[2];
        Rig rig;
        s.prepare (rig.sr);
        rig.run (s, 4.0);
        rig.set ("in_gain", -6.0f - rig.proc->inTruePeak.truePeakDb());   // entrada ya en -6 dBTP
        rig.set ("loud_on", 1.0f); rig.set ("clip_on", 1.0f); rig.set ("loud_auto", 0.0f);
        rig.set ("drive", 7.0f);
        rig.run (s, 4.0);
        auto& cp = rig.proc->getCopiloto();
        orbita::copiloto::Settings cs; cs.apiKey = "sk-ant-test";
        cp.setSettingsForTest (cs);
        cp.setTransport ([] (const orbita::copiloto::Settings&, const juce::String&, juce::String& resp, orbita::copiloto::Connection&)
        {
            resp = toolReply (R"([{"instancia":"","parametro":"drive","valor":12,"motivo":"mas volumen"}])");
            return 200;
        });
        cp.send ("subilo bastante");
        cp.waitIdle (5000);
        const int lineId = cp.getLines().back().id;
        check ("se aplico el empuje de a 3 dB como maximo (" + juce::String (rig.get ("drive"), 1) + ")", std::abs (rig.get ("drive") - 10.0f) < 0.05f);
        rig.run (s, 8.0);
        bool undone = false; juce::String details;
        for (auto& l : cp.getLines()) if (l.id == lineId) { undone = l.undone; details = l.details.joinIntoString (" | "); }
        std::printf ("  chat: %s\n  ultimo: %s\n", details.toRawUTF8(), cp.getLines().back().text.toRawUTF8());
        check ("se deshizo solo y lo avisa", undone && details.contains ("Deshecho") && cp.getLines().back().kind == orbita::copiloto::Line::error);
        check ("el empuje volvio a 7 dB (" + juce::String (rig.get ("drive"), 1) + ")", std::abs (rig.get ("drive") - 7.0f) < 0.05f);
        cp.onChange = nullptr;
    }

    std::printf ("\n%s (%d fallas)\n", failures == 0 ? "TODO OK" : "HAY FALLAS", failures);
    return failures == 0 ? 0 : 1;
}
