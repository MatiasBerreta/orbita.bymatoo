#include <juce_audio_formats/juce_audio_formats.h>
#include "PluginProcessor.h"
#include "PluginEditor.h"

ApogeoProcessor::ApogeoProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, &undoManager, "APOGEO", createLayout())
{
    targetParam = apvts.getRawParameterValue ("target");
    ceilingParam = apvts.getRawParameterValue ("ceiling");
    inGain = apvts.getRawParameterValue ("in_gain");
    inAuto = apvts.getRawParameterValue ("in_auto");
    dcOn = apvts.getRawParameterValue ("dc_on");
    subOn = apvts.getRawParameterValue ("sub_on");
    subFreq = apvts.getRawParameterValue ("sub_freq");
    subSlope = apvts.getRawParameterValue ("sub_slope");
    polL = apvts.getRawParameterValue ("pol_l");
    polR = apvts.getRawParameterValue ("pol_r");
    balance = apvts.getRawParameterValue ("balance");
    loudOn = apvts.getRawParameterValue ("loud_on");
    drive = apvts.getRawParameterValue ("drive");
    clipOn = apvts.getRawParameterValue ("clip_on");
    clipMode = apvts.getRawParameterValue ("clip_mode");
    clipThr = apvts.getRawParameterValue ("clip_thr");
    release = apvts.getRawParameterValue ("release");
    loudAuto = apvts.getRawParameterValue ("loud_auto");
    eqOn = apvts.getRawParameterValue ("eq_on");
    eqPhase = apvts.getRawParameterValue ("eq_phase");
    resOn = apvts.getRawParameterValue ("res_on");
    resDepth = apvts.getRawParameterValue ("res_depth");
    resThr = apvts.getRawParameterValue ("res_thr");
    for (int b = 0; b < orbita::EqEngine::kBands; ++b)
    {
        const char* names[] { "on", "freq", "gain", "q", "mode", "dyn", "thr" };
        for (int k = 0; k < 7; ++k)
            bandParams[(size_t) b][(size_t) k] = apvts.getRawParameterValue (bandParam (b, names[k]));
    }
    scopeL.assign ((size_t) apogeo::kScopeFifoSize, 0.0f);
    scopeR.assign ((size_t) apogeo::kScopeFifoSize, 0.0f);
    startTimerHz (4);
}

void ApogeoProcessor::updateInputStage()
{
    orbita::InputStage::Settings s;
    s.gainDb = inGain->load();
    s.dcRemove = dcOn->load() > 0.5f;
    s.subsonic = subOn->load() > 0.5f;
    s.subFreq = subFreq->load();
    s.subOrder = 2 << juce::jlimit (0, 2, (int) std::lround (subSlope->load()));   // 2, 4, 8
    s.invertL = polL->load() > 0.5f;
    s.invertR = polR->load() > 0.5f;
    s.balance = balance->load() / 100.0f;
    inputStage.setSettings (s);
}

// Gain staging automático (hilo de mensajes): lleva los picos de la entrada a -6 dBTP,
// para que la cadena trabaje a un nivel sano. Límite de seguridad: ±18 dB.
void ApogeoProcessor::timerCallback()
{
    autoLoudnessStep();
    updateLinearPhase();
    analysisStep();
    referenceTimer();
    watchStep();

    const bool autoOn = inAuto->load() > 0.5f;
    if (autoOn && ! lastAuto)
    {
        inResetRequested.store (true);
        autoSince = nowMs();
    }
    lastAuto = autoOn;
    if (! autoOn)
        return;

    const float integ = inLoudness.integrated.load();
    const bool enoughTime = nowMs() - autoSince > 3000.0;
    if (integ <= -70.0f || ! enoughTime)
        return;

    float g = kStagingPeakDb - inTruePeak.truePeakDb();
    g = juce::jlimit (-18.0f, 18.0f, g);
    autoGainDb.store (g);

    if (auto* p = apvts.getParameter ("in_gain"))
        if (std::fabs (p->convertFrom0to1 (p->getValue()) - g) > 0.1f)
            p->setValueNotifyingHost (p->convertTo0to1 (g));
}

//==============================================================================
// Loudness final: empuje -> sobremuestreo x4 -> clipper -> limitador con lookahead -> bajada.
// La latencia es siempre la misma (aunque el limitador esté apagado), así Ableton nunca re-sincroniza.
void ApogeoProcessor::processLoudness (juce::AudioBuffer<float>& buffer, int numCh)
{
    if (oversampler == nullptr)
        return;

    const int n = buffer.getNumSamples();
    const bool on = loudOn->load() > 0.5f;
    const double sr = currentSampleRate.load();

    // copia seca (para que con LOUDNESS apagado la salida sea exactamente la entrada, solo demorada)
    for (int ch = 0; ch < 2; ++ch)
    {
        const float* x = buffer.getReadPointer (numCh > 1 ? ch : 0);
        float* ring = loudDryRing.getWritePointer (ch);
        for (int i = 0; i < n; ++i) ring[(loudDryPos + i) & (kRing - 1)] = x[i];
    }

    // empuje (drive) suavizado
    const double target = on ? juce::Decibels::decibelsToGain ((double) drive->load()) : 1.0;
    const double coef = 1.0 - std::exp (-1.0 / (0.05 * sr));
    float* l = buffer.getWritePointer (0);
    float* r = numCh > 1 ? buffer.getWritePointer (1) : nullptr;
    double g = driveGain;
    for (int i = 0; i < n; ++i)
    {
        g += coef * (target - g);
        l[i] = (float) (l[i] * g);
        if (r != nullptr) r[i] = (float) (r[i] * g);
    }
    driveGain = g;

    const float ceilDb = ceilingParam->load();
    const float ceilOs = juce::Decibels::decibelsToGain (ceilDb - 0.1f);
    const float ceilTp = juce::Decibels::decibelsToGain (ceilDb - 0.05f);
    const float clipT = juce::Decibels::decibelsToGain (ceilDb + clipThr->load());
    const bool doClip = on && clipOn->load() > 0.5f;
    const bool softClip = clipMode->load() < 0.5f;
    limiter.setParams (ceilOs, release->load());

    float gr = 0.0f, clipGr = 0.0f;
    for (int start = 0; start < n; start += maxBlock)
    {
        const int len = juce::jmin (maxBlock, n - start);
        juce::dsp::AudioBlock<float> block (buffer.getArrayOfWritePointers(), (size_t) numCh, (size_t) start, (size_t) len);
        auto up = oversampler->processSamplesUp (block);
        float* ul = up.getChannelPointer (0);
        float* ur = numCh > 1 ? up.getChannelPointer (1) : ul;
        const int un = (int) up.getNumSamples();

        if (doClip)
        {
            // reducción del clipper = cuánto bajó el pico más afectado (se mide para no empujar a ciegas)
            float worst = 1.0f;
            for (float* p : { ul, ur })
            {
                for (int i = 0; i < un; ++i)
                {
                    const float x = p[i];
                    const float y = softClip ? orbita::Clipper::soft (x, clipT) : orbita::Clipper::hard (x, clipT);
                    if (std::fabs (x) > 1.0e-4f)
                        worst = juce::jmin (worst, std::fabs (y) / std::fabs (x));
                    p[i] = y;
                }
                if (ur == ul) break;
            }
            clipGr = juce::jmax (clipGr, -juce::Decibels::gainToDecibels (worst, -60.0f));
        }

        gr = juce::jmax (gr, limiter.process (ul, ur, un, on));
        oversampler->processSamplesDown (block);

        // etapa final de true peak (picos entre muestras que deja el filtro de bajada)
        float* bl = buffer.getWritePointer (0) + start;
        float* br = numCh > 1 ? buffer.getWritePointer (1) + start : bl;
        gr = juce::jmax (gr, tpStage.process (bl, br, len, ceilTp, on));
    }

    // seguro final a nivel de muestra
    if (on)
    {
        const float c = juce::Decibels::decibelsToGain (ceilDb);
        for (int ch = 0; ch < numCh; ++ch)
            juce::FloatVectorOperations::clip (buffer.getWritePointer (ch), buffer.getReadPointer (ch), -c, c, n);
    }

    // apagado: entrada demorada sin tocar (el filtro del sobremuestreo no cambia los picos); al prender o
    // apagar, fundido de 30 ms
    loudMix.setTargetValue (on ? 1.0f : 0.0f);
    if (loudMix.isSmoothing() || loudMix.getTargetValue() < 0.5f)
    {
        const int lat = stageLatency (4);
        for (int i = 0; i < n; ++i)
        {
            const float w = loudMix.getNextValue();
            const int idx = (loudDryPos + i - lat) & (kRing - 1);
            for (int ch = 0; ch < numCh; ++ch)
            {
                float* y = buffer.getWritePointer (ch);
                y[i] = loudDryRing.getSample (ch, idx) + w * (y[i] - loudDryRing.getSample (ch, idx));
            }
        }
    }
    loudDryPos = (loudDryPos + n) & (kRing - 1);

    if (gr > grForUi.load()) grForUi.store (gr);
    if (gr > grForTimer.load()) grForTimer.store (gr);
    if (clipGr > clipGrForUi.load()) clipGrForUi.store (clipGr);
    if (clipGr > clipGrForTimer.load()) clipGrForTimer.store (clipGr);
}

// AUTO LOUDNESS (hilo de mensajes): sube o baja el empuje para que las partes fuertes (drops)
// lleguen al objetivo, pero nunca a costa de distorsión: mide el limitador Y el clipper; no sube si
// alguno pasa su límite "suave" y baja el empuje si alguno pasa el "máximo". Si no llega al objetivo
// limpio, se queda más bajo y lo avisa (estado 4).
void ApogeoProcessor::autoLoudnessStep()
{
    const float limNow = grForTimer.exchange (0.0f), clipNow = clipGrForTimer.exchange (0.0f);
    grHoldTimer = juce::jmax (limNow, grHoldTimer - 0.75f);
    grRecentDb.store (grHoldTimer);
    clipHoldTimer = juce::jmax (clipNow, clipHoldTimer - 0.5f);
    clipRecentDb.store (clipHoldTimer);
    // para decidir se usa el máximo real de los últimos 3 s (los golpes de kick varían de uno a otro)
    limWindow[(size_t) winPos] = limNow;
    clipWindow[(size_t) winPos] = clipNow;
    winPos = (winPos + 1) % (int) limWindow.size();
    const float lim3 = *std::max_element (limWindow.begin(), limWindow.end());
    const float clip3 = *std::max_element (clipWindow.begin(), clipWindow.end());

    const bool autoOn = loudAuto->load() > 0.5f && loudOn->load() > 0.5f;
    const double now = nowMs();
    if (! autoOn)
    {
        loudAutoState.store (0);
        lastLoudAuto = false;
        return;
    }
    if (! lastLoudAuto || loudAutoRestart.exchange (false))
    {
        lastLoudAuto = true;
        loudAutoSince = now;
        loudMaxShortTerm = -100.0f;
        cleanDriveCap = 18.0f;
        driveHistory.clear();
        stTrail.fill (1000.0f);
        loudAutoState.store (1);
    }

    const float st = loudness.shortTerm.load();
    if (st <= -70.0f || now - loudAutoSince < 3500.0)
    {
        loudAutoState.store (1);   // esperando que el corto plazo (3 s) refleje la cadena actual
        return;
    }

    if (now - lastLoudAdjust < 750.0)
        return;   // esperando que se asiente el último ajuste

    auto* p = apvts.getParameter ("drive");
    if (p == nullptr) return;
    const float cur = p->convertFrom0to1 (p->getValue());
    auto setDrive = [&] (float next)
    {
        p->setValueNotifyingHost (p->convertTo0to1 (next));
        driveHistory.push_back ({ now, next - cur });
        lastLoudAdjust = now;
    };

    // seguridad primero: si el limitador o el clipper se pasan del máximo, baja el empuje (también en los breaks)
    // y recuerda hasta dónde se puede subir limpio, para no volver a pasarse (sin ir y venir)
    if (lim3 > kLimiterMaxDb || clip3 > kClipMaxDb)
    {
        const float excess = juce::jmax (lim3 - kLimiterSoftDb, clip3 - kClipSoftDb);
        const float next = juce::jmax (0.0f, cur - juce::jlimit (0.5f, 2.0f, excess));
        cleanDriveCap = juce::jmin (cleanDriveCap, juce::jmax (0.0f, cur - 1.0f));
        if (next < cur - 0.05f) setDrive (next);
        else lastLoudAdjust = now;
        limWindow.fill (0.0f);   // la próxima decisión, con lo que suene después de bajar
        clipWindow.fill (0.0f);
        loudAutoState.store (4);
        return;
    }

    // el corto plazo es un promedio de 3 s: los cambios recientes todavía no se ven del todo.
    // Se predice dónde va a quedar para no pasarse del objetivo.
    while (! driveHistory.empty() && now - driveHistory.front().first > 3000.0)
        driveHistory.erase (driveHistory.begin());
    float pending = 0.0f;
    for (auto& h : driveHistory)
        pending += h.second * (float) (1.0 - (now - h.first) / 3000.0);
    loudMaxShortTerm = juce::jmax (st + pending, loudMaxShortTerm - 0.05f);
    if (st + pending < loudMaxShortTerm - 1.5f)
        return;   // fuera de la parte fuerte (intro, break, entrada al drop): no se toca el empuje
                  // (si se subiera en el break, al volver el drop se pasaría)

    // ¿el corto plazo "asentado" (sin contar los cambios propios) sigue subiendo? -> vuelta de un break
    stTrail[(size_t) stPos] = st + pending;
    stPos = (stPos + 1) % (int) stTrail.size();
    const auto [stLo, stHi] = std::minmax_element (stTrail.begin(), stTrail.end());
    const bool stRising = *stHi - *stLo > 1.0f;   // sube o baja (entrada o salida de un break): no es momento de subir
    const float err = getTargetLufs() - (st + pending);
    if (std::fabs (err) < 0.3f)
    {
        loudAutoState.store (3);
        return;
    }

    float step = juce::jlimit (-1.5f, 1.0f, 0.7f * err);
    if (step > 0.0f)
    {
        // cerca de los límites sube de a poco; en el límite suave (o en el tope limpio) no sube más
        // la reducción crece casi 1:1 con el empuje y varía de golpe a golpe: se usa la mitad del margen
        const float room = juce::jmin (kLimiterSoftDb - lim3, kClipSoftDb - clip3);
        if (stRising)
            return;   // el corto plazo se está moviendo (break): esperar a que se asiente
        const float next = juce::jmin (cleanDriveCap, cur + juce::jmin (step, 0.5f * room));
        if (room < 0.3f || next <= cur + 0.05f)
        {
            loudAutoState.store (4);   // no llega al objetivo sin distorsionar: se queda acá
            return;
        }
        setDrive (next);
    }
    else
    {
        const float next = juce::jmax (0.0f, cur + step);
        if (next < cur - 0.05f) setDrive (next);
    }
    loudAutoState.store (2);
}

juce::AudioProcessorValueTreeState::ParameterLayout ApogeoProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    juce::StringArray targets;
    for (const auto& t : apogeo::kTargets)
        targets.add (t.name);

    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "target", 1 }, "Target", targets, 0));
    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "ceiling", 1 }, "TP Ceiling",
        juce::NormalisableRange<float> (-3.0f, -0.1f, 0.1f), -1.0f,
        juce::AudioParameterFloatAttributes().withLabel ("dBTP")));

    // 1 · Entrada
    using juce::ParameterID;
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "in_gain", 1 }, "Input Gain",
        juce::NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "in_auto", 1 }, "Auto Gain", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "dc_on", 1 }, "DC Removal", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "sub_on", 1 }, "Subsonic", false));
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "sub_freq", 1 }, "Subsonic Freq",
        juce::NormalisableRange<float> (10.0f, 60.0f, 0.5f, 0.6f), 25.0f, juce::AudioParameterFloatAttributes().withLabel ("Hz")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { "sub_slope", 1 }, "Subsonic Slope",
        juce::StringArray { "12 dB/oct", "24 dB/oct", "48 dB/oct" }, 1));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "pol_l", 1 }, "Invert L", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "pol_r", 1 }, "Invert R", false));
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "balance", 1 }, "Balance",
        juce::NormalisableRange<float> (-100.0f, 100.0f, 1.0f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("%")));

    // Loudness final (arranca apagado: con el plugin recién puesto el tema suena igual que sin él)
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "loud_on", 1 }, "Limiter", false));
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "drive", 1 }, "Drive",
        juce::NormalisableRange<float> (0.0f, 24.0f, 0.1f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "clip_on", 1 }, "Clipper", false));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { "clip_mode", 1 }, "Clip Mode",
        juce::StringArray { "Suave", "Duro" }, 0));
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "clip_thr", 1 }, "Clip Threshold",
        juce::NormalisableRange<float> (0.0f, 6.0f, 0.1f), 1.5f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "release", 1 }, "Release",
        juce::NormalisableRange<float> (5.0f, 500.0f, 1.0f, 0.4f), 80.0f, juce::AudioParameterFloatAttributes().withLabel ("ms")));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "loud_auto", 1 }, "Auto Loudness", false));

    // EQ: 6 bandas (1 = shelf de graves, 2-5 = campanas, 6 = shelf de aire)
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "eq_on", 1 }, "EQ", true));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { "eq_phase", 1 }, "EQ Phase",
        juce::StringArray { "Fase minima", "Fase lineal" }, 0));
    const float defFreq[] { 60.0f, 200.0f, 500.0f, 2500.0f, 6000.0f, 12000.0f };
    for (int b = 0; b < orbita::EqEngine::kBands; ++b)
    {
        const juce::String n = "Band " + juce::String (b + 1) + " ";
        const bool shelf = (b == 0 || b == orbita::EqEngine::kBands - 1);
        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { bandParam (b, "on"), 1 }, n + "On", false));
        layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { bandParam (b, "freq"), 1 }, n + "Freq",
            juce::NormalisableRange<float> (20.0f, 20000.0f, 0.1f, 0.25f), defFreq[b], juce::AudioParameterFloatAttributes().withLabel ("Hz")));
        layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { bandParam (b, "gain"), 1 }, n + "Gain",
            juce::NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
        layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { bandParam (b, "q"), 1 }, n + "Q",
            juce::NormalisableRange<float> (0.3f, 10.0f, 0.01f, 0.5f), shelf ? 0.7f : 1.0f));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { bandParam (b, "mode"), 1 }, n + "Mode",
            juce::StringArray { "Stereo", "Mid", "Side" }, 0));
        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { bandParam (b, "dyn"), 1 }, n + "Dynamic", false));
        layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { bandParam (b, "thr"), 1 }, n + "Threshold",
            juce::NormalisableRange<float> (-60.0f, 0.0f, 0.1f), -30.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
    }

    // Supresor de resonancias
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "res_on", 1 }, "Resonance Suppressor", false));
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "res_depth", 1 }, "Suppressor Depth",
        juce::NormalisableRange<float> (0.0f, 12.0f, 0.1f), 4.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));
    layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { "res_thr", 1 }, "Suppressor Threshold",
        juce::NormalisableRange<float> (2.0f, 15.0f, 0.1f), 6.0f, juce::AudioParameterFloatAttributes().withLabel ("dB")));

    // Dinámica: transientes, multibanda (3-5 bandas), de-esser, glue, paralelo
    auto pct = [] (const char* id, const char* name, float def)
    {
        return std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, 1 }, name,
            juce::NormalisableRange<float> (-100.0f, 100.0f, 1.0f), def, juce::AudioParameterFloatAttributes().withLabel ("%"));
    };
    auto fl = [] (const juce::String& id, const juce::String& name, float lo, float hi, float step, float skew, float def, const char* unit)
    {
        return std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, 1 }, name,
            juce::NormalisableRange<float> (lo, hi, step, skew), def, juce::AudioParameterFloatAttributes().withLabel (unit));
    };
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "tr_on", 1 }, "Transient Shaper", false));
    layout.add (pct ("tr_att", "Transient Attack", 0.0f));
    layout.add (pct ("tr_sus", "Transient Sustain", 0.0f));

    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "mb_on", 1 }, "Multiband", false));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { "mb_bands", 1 }, "Multiband Bands",
        juce::StringArray { "3 bandas", "4 bandas", "5 bandas" }, 1));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { "mb_ms", 1 }, "Multiband Mode",
        juce::StringArray { "Stereo", "Mid/Side" }, 0));
    const float xoDef[] { 120.0f, 500.0f, 2500.0f, 8000.0f };
    for (int i = 0; i < 4; ++i)
        layout.add (fl ("xo" + juce::String (i + 1), "Crossover " + juce::String (i + 1), 40.0f, 16000.0f, 1.0f, 0.25f, xoDef[i], "Hz"));
    for (int b = 0; b < 5; ++b)
    {
        const juce::String p = "m" + juce::String (b + 1) + "_", n = "MB " + juce::String (b + 1) + " ";
        layout.add (fl (p + "thr", n + "Threshold", -60.0f, 0.0f, 0.1f, 1.0f, -18.0f, "dB"));
        layout.add (fl (p + "ratio", n + "Ratio", 1.0f, 10.0f, 0.01f, 0.5f, 2.0f, ":1"));
        layout.add (fl (p + "att", n + "Attack", 0.1f, 200.0f, 0.1f, 0.35f, 15.0f, "ms"));
        layout.add (fl (p + "rel", n + "Release", 10.0f, 2000.0f, 1.0f, 0.35f, 150.0f, "ms"));
        layout.add (fl (p + "gain", n + "Makeup", -12.0f, 12.0f, 0.1f, 1.0f, 0.0f, "dB"));
        layout.add (fl (p + "up", n + "Upward", 0.0f, 6.0f, 0.1f, 1.0f, 0.0f, "dB"));
    }

    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "ds_on", 1 }, "De-esser", false));
    layout.add (fl ("ds_freq", "De-esser Freq", 3000.0f, 12000.0f, 1.0f, 0.5f, 6500.0f, "Hz"));
    layout.add (fl ("ds_thr", "De-esser Threshold", -50.0f, 0.0f, 0.1f, 1.0f, -24.0f, "dB"));
    layout.add (fl ("ds_range", "De-esser Range", 0.0f, 12.0f, 0.1f, 1.0f, 4.0f, "dB"));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "ds_wide", 1 }, "De-esser Wide", false));

    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "glue_on", 1 }, "Glue", false));
    layout.add (fl ("glue_thr", "Glue Threshold", -40.0f, 0.0f, 0.1f, 1.0f, -12.0f, "dB"));
    layout.add (fl ("glue_ratio", "Glue Ratio", 1.0f, 10.0f, 0.01f, 0.5f, 2.0f, ":1"));
    layout.add (fl ("glue_att", "Glue Attack", 0.1f, 100.0f, 0.1f, 0.35f, 30.0f, "ms"));
    layout.add (fl ("glue_rel", "Glue Release", 50.0f, 1500.0f, 1.0f, 0.4f, 300.0f, "ms"));
    layout.add (fl ("glue_gain", "Glue Makeup", -6.0f, 12.0f, 0.1f, 1.0f, 0.0f, "dB"));

    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "anti_pump", 1 }, "Anti Pumping", true));
    layout.add (fl ("dyn_mix", "Dynamics Mix", 0.0f, 100.0f, 1.0f, 1.0f, 100.0f, "%"));

    // Saturación
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "sat_on", 1 }, "Saturation", false));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { "sat_mode", 1 }, "Saturation Mode",
        juce::StringArray { "Cinta", juce::String::fromUTF8 ("V\xc3\xa1lvula"), "Transistor" }, 0));
    layout.add (fl ("sat_drive", "Saturation Drive", 0.0f, 24.0f, 0.1f, 1.0f, 2.0f, "dB"));
    layout.add (fl ("sat_low", "Saturation Low", 0.0f, 100.0f, 1.0f, 1.0f, 50.0f, "%"));
    layout.add (fl ("sat_mid", "Saturation Mid", 0.0f, 100.0f, 1.0f, 1.0f, 100.0f, "%"));
    layout.add (fl ("sat_high", "Saturation High", 0.0f, 100.0f, 1.0f, 1.0f, 70.0f, "%"));
    layout.add (fl ("sat_excite", "Exciter", 0.0f, 100.0f, 1.0f, 1.0f, 0.0f, "%"));
    layout.add (fl ("sat_sub", "Sub Harmonics", 0.0f, 100.0f, 1.0f, 1.0f, 0.0f, "%"));
    layout.add (fl ("sat_mix", "Saturation Mix", 0.0f, 100.0f, 1.0f, 1.0f, 100.0f, "%"));
    layout.add (fl ("sat_out", "Saturation Output", -12.0f, 12.0f, 0.1f, 1.0f, 0.0f, "dB"));

    // Estéreo
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "st_on", 1 }, "Stereo", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "st_mono", 1 }, "Mono Bass", true));
    layout.add (fl ("st_mono_freq", "Mono Bass Freq", 40.0f, 250.0f, 1.0f, 0.6f, 120.0f, "Hz"));
    layout.add (fl ("st_w_low", "Width Low", 0.0f, 200.0f, 1.0f, 1.0f, 100.0f, "%"));
    layout.add (fl ("st_w_mid", "Width Mid", 0.0f, 200.0f, 1.0f, 1.0f, 100.0f, "%"));
    layout.add (fl ("st_w_high", "Width High", 0.0f, 200.0f, 1.0f, 1.0f, 100.0f, "%"));
    layout.add (fl ("st_high_freq", "Width High Freq", 1500.0f, 12000.0f, 1.0f, 0.5f, 4000.0f, "Hz"));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "st_corr", 1 }, "Correlation Fix", false));
    layout.add (fl ("st_corr_min", "Correlation Min", -50.0f, 50.0f, 1.0f, 1.0f, 0.0f, "%"));

    // Estilo (para "Analizar y masterizar")
    {
        juce::StringArray styles;
        for (auto& s : orbita::kStyles) styles.add (s.name);
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { "style", 1 }, "Style", styles, 0));
    }

    // Orden de la cadena, monitoreo (solo escucha) y salida
    {
        auto u = [] (const char* s) { return juce::String::fromUTF8 (s); };
        auto choice = [&] (const char* id, const char* name, juce::StringArray items, int def)
        {
            layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { id, 1 }, name, items, def));
        };
        choice ("chain_order", "Chain Order", { u ("EQ \xe2\x80\xba Din\xc3\xa1mica \xe2\x80\xba Saturaci\xc3\xb3n \xe2\x80\xba Est\xc3\xa9reo"),
                                                 u ("Din\xc3\xa1mica \xe2\x80\xba EQ \xe2\x80\xba Saturaci\xc3\xb3n \xe2\x80\xba Est\xc3\xa9reo"),
                                                 u ("EQ \xe2\x80\xba Saturaci\xc3\xb3n \xe2\x80\xba Din\xc3\xa1mica \xe2\x80\xba Est\xc3\xa9reo"),
                                                 u ("Saturaci\xc3\xb3n \xe2\x80\xba EQ \xe2\x80\xba Din\xc3\xa1mica \xe2\x80\xba Est\xc3\xa9reo") }, 0);
        choice ("mon_mode", "Listen Mode", { u ("Escucha: est\xc3\xa9reo"), "Escucha: mono", "Escucha: mid", "Escucha: side",
                                             "Escucha: solo L", "Escucha: solo R" }, 0);
        choice ("mon_solo", "Band Solo", { "Banda: todas", "Banda: graves", "Banda: medios", "Banda: agudos" }, 0);
        choice ("mon_delta", "Delta", { "Delta: apagado", "Delta: EQ", u ("Delta: din\xc3\xa1mica"), u ("Delta: saturaci\xc3\xb3n"),
                                        u ("Delta: est\xc3\xa9reo"), "Delta: loudness" }, 0);
        choice ("mon_sim", "Playback Sim", { "Sistema: estudio", "Sistema: club", "Sistema: auto", "Sistema: celular",
                                             "Sistema: laptop", "Sistema: auriculares" }, 0);
        choice ("mon_codec", "Codec Preview", { u ("C\xc3\xb3" "dec: ninguno"), u ("C\xc3\xb3" "dec: MP3 128 (simulado)"),
                                                u ("C\xc3\xb3" "dec: AAC 256 (simulado)") }, 0);
        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "mon_bypass", 1 }, "Matched Bypass", false));
        choice ("dither", "Dither", { "Dither: apagado", "Dither: 24 bit", "Dither: 16 bit" }, 0);
        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { "dither_shape", 1 }, "Noise Shaping", true));
    }
    return layout;
}

bool ApogeoProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void ApogeoProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate.store (sampleRate);
    loudness.prepare (sampleRate);
    truePeak.reset();
    inLoudness.prepare (sampleRate);
    inTruePeak.reset();
    inputStage.prepare (sampleRate);
    updateInputStage();
    correlation.prepare (sampleRate);
    for (auto& p : blockPeak) p.store (0.0f);
    for (auto& d : dcOffset) d.store (0.0f);
    dcState = {};
    dcCoef = 1.0 - std::exp (-1.0 / (2.0 * sampleRate));   // media móvil de ~2 s
    scopeFifo.reset();
    // loudness final: sobremuestreo x4 (FIR de fase lineal) + lookahead de 1,5 ms
    maxBlock = juce::jmax (32, samplesPerBlock);
    oversampler = std::make_unique<juce::dsp::Oversampling<float>> (2, 2, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
    oversampler->initProcessing ((size_t) maxBlock);
    lookaheadBase = juce::jmax (1, (int) std::lround (0.0015 * sampleRate));
    limiter.prepare (sampleRate * 4.0, lookaheadBase * 4, maxBlock * 4);
    tpStage.prepare (sampleRate, maxBlock);

    // EQ + supresor
    eq.prepare (sampleRate);
    suppressor.prepare (sampleRate);
    dynamics.prepare (sampleRate);
    stereo.prepare (sampleRate);
    analyzer.prepare (sampleRate);
    monitor.prepare (sampleRate);
    dither.reset();
    codecPeak.reset();
    bypassRing.setSize (2, kRing, false, true, true);
    deltaRing.setSize (2, kRing, false, true, true);
    loudDryRing.setSize (2, kRing, false, true, true);
    loudDryPos = 0;
    loudMix.reset (sampleRate, 0.03);
    loudMix.setCurrentAndTargetValue (apvts.getRawParameterValue ("loud_on")->load() > 0.5f ? 1.0f : 0.0f);
    deltaOut.setSize (2, juce::jmax (8192, samplesPerBlock), false, true, true);
    bypassRing.clear();
    deltaRing.clear();
    deltaOut.clear();
    bypassPos = deltaPos = 0;
    bypassGain.reset (sampleRate, 0.2);
    bypassGain.setCurrentAndTargetValue (1.0f);
    refMix.reset (sampleRate, 0.05);
    refMix.setCurrentAndTargetValue (refListen.load() ? 1.0f : 0.0f);

    // saturación (x4 propio)
    satOs = std::make_unique<juce::dsp::Oversampling<float>> (2, 2, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
    satOs->initProcessing ((size_t) maxBlock);
    satLatency = (int) std::lround (satOs->getLatencyInSamples());
    saturator.prepare (sampleRate * 4.0);
    subHarmonic.prepare (sampleRate);
    satWet.setSize (2, maxBlock, false, true, true);
    satUpDry.setSize (2, maxBlock * 4, false, true, true);
    satDelay.setSize (2, juce::jmax (1, satLatency), false, true, true);
    satDelay.clear();
    satDelayPos = 0;
    satOnSmooth.reset (sampleRate, 0.03);
    satOnSmooth.setCurrentAndTargetValue (apvts.getRawParameterValue ("sat_on")->load() > 0.5f ? 1.0f : 0.0f);
    stOnSmooth.reset (sampleRate, 0.03);
    stOnSmooth.setCurrentAndTargetValue (apvts.getRawParameterValue ("st_on")->load() > 0.5f ? 1.0f : 0.0f);
    stDry.setSize (2, maxBlock, false, true, true);
    stereoIdle = false;
    firSize = sampleRate <= 50000.0 ? 8192 : (sampleRate <= 100000.0 ? 16384 : 32768);
    linearFir.prepare ({ sampleRate, (juce::uint32) maxBlock, 2 });
    linearFir.reset();
    lastFirKey = {};
    sideScratch.setSize (1, maxBlock, false, true, true);
    driveGain = juce::Decibels::decibelsToGain ((double) drive->load());
    grForUi.store (0.0f);
    grForTimer.store (0.0f);
    clipGrForUi.store (0.0f);
    clipGrForTimer.store (0.0f);

    linearActive.store (eqPhase->load() > 0.5f);
    dynamics.setSplitActive (apvts.getRawParameterValue ("mb_on")->load() > 0.5f);
    updateLinearPhase();
    const int lat = computeLatency();
    latencySamples.store (lat);
    setLatencySamples (lat);
}

float ApogeoProcessor::getTargetLufs() const
{
    const int i = juce::jlimit (0, (int) apogeo::kTargets.size() - 1, (int) std::lround (targetParam->load()));
    if (i == (int) apogeo::kTargets.size() - 1)   // igual a la referencia
        if (auto* r = refAudio.load())
            return juce::jlimit (-20.0f, -4.0f, r->lufs);
    return apogeo::kTargets[(size_t) i].lufs;
}

void ApogeoProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numIn = getTotalNumInputChannels();
    for (int ch = numIn; ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, buffer.getNumSamples());

    const int n = buffer.getNumSamples();
    const int numCh = juce::jmin (2, buffer.getNumChannels());
    if (n == 0 || numCh == 0)
        return;

    if (resetRequested.exchange (false))
    {
        loudness.resetIntegrated();
        truePeak.reset();
        inLoudness.resetIntegrated();
        inTruePeak.reset();
    }
    if (inResetRequested.exchange (false))
    {
        inLoudness.resetIntegrated();
        inTruePeak.reset();
    }

    juce::int64 hostPos = -1;
    bool playing = false;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            if (auto bpm = pos->getBpm())
                hostBpm.store (*bpm);
            if (auto t = pos->getTimeInSamples())
                hostPos = *t;
            playing = pos->getIsPlaying();
        }
    blockCounter.fetch_add (1, std::memory_order_relaxed);

    const float* chans[2] { buffer.getReadPointer (0), buffer.getReadPointer (numCh > 1 ? 1 : 0) };

    // medición de la entrada cruda (DC offset incluido)
    inLoudness.process (chans, numCh, n);
    inTruePeak.process (chans, numCh, n);
    for (int ch = 0; ch < 2; ++ch)
    {
        float* ring = bypassRing.getWritePointer (ch);
        for (int i = 0; i < n; ++i) ring[(bypassPos + i) & (kRing - 1)] = chans[ch][i];
    }
    if (dspResetRequested.exchange (false)) resetDsp();
    for (int ch = 0; ch < numCh; ++ch)
    {
        double dc = dcState[(size_t) ch];
        for (int i = 0; i < n; ++i)
            dc += dcCoef * ((double) chans[ch][i] - dc);
        dcState[(size_t) ch] = dc;
        dcOffset[(size_t) ch].store ((float) dc);
    }

    // 1 · Entrada
    updateInputStage();
    inputStage.process (buffer.getArrayOfWritePointers(), numCh, n);
    analyzer.push (buffer.getReadPointer (0), numCh > 1 ? buffer.getReadPointer (1) : nullptr, n);

    // Cadena: EQ (+ supresor), dinámica, saturación y estéreo en el orden elegido; loudness siempre al final.
    // "Delta" guarda la diferencia (salida - entrada alineada) del módulo elegido para escucharla.
    {
        static constexpr int kOrders[4][4] { { 0, 1, 2, 3 }, { 1, 0, 2, 3 }, { 0, 2, 1, 3 }, { 2, 0, 1, 3 } };
        const int order = juce::jlimit (0, 3, (int) std::lround (apvts.getRawParameterValue ("chain_order")->load()));
        const int delta = (int) std::lround (apvts.getRawParameterValue ("mon_delta")->load()) - 1;
        deltaValid = false;
        for (int k = 0; k < 4; ++k)
        {
            const int s = kOrders[order][k];
            if (s == delta) deltaBegin (buffer, numCh);
            runStage (s, buffer, numCh);
            if (s == delta) deltaEnd (buffer, numCh, stageLatency (s));
        }
        if (delta == 4) deltaBegin (buffer, numCh);
        processLoudness (buffer, numCh);
        if (delta == 4) deltaEnd (buffer, numCh, stageLatency (4));
        if (delta >= 0) deltaPos = (deltaPos + n) & (kRing - 1);
    }

    // red de seguridad: si algo produjo NaN/inf, silencio y se reinicia el DSP en el próximo bloque
    for (int ch = 0; ch < numCh; ++ch)
    {
        const float* x = buffer.getReadPointer (ch);
        for (int i = 0; i < n; ++i)
            if (! std::isfinite (x[i]))
            {
                buffer.clear();
                dspResetRequested.store (true);
                break;
            }
    }

    // dither: lo último que toca la señal real
    {
        const int d = (int) std::lround (apvts.getRawParameterValue ("dither")->load());
        dither.process (buffer.getArrayOfWritePointers(), numCh, n, d == 1 ? 24 : (d == 2 ? 16 : 0),
                        apvts.getRawParameterValue ("dither_shape")->load() > 0.5f);
    }

    // medición de la salida
    loudness.process (chans, numCh, n);
    truePeak.process (chans, numCh, n);
    correlation.process (chans[0], chans[1], n);

    for (int ch = 0; ch < 2; ++ch)
    {
        const float* x = chans[ch];
        float pk = 0.0f;
        for (int i = 0; i < n; ++i)
            pk = std::fmax (pk, std::fabs (x[i]));
        if (pk > blockPeak[(size_t) ch].load())
            blockPeak[(size_t) ch].store (pk);
    }

    // solo escucha (no cambia lo medido): bypass igualado, delta, modos, simulador, códec, referencia
    renderMonitoring (buffer, numCh);
    bypassPos = (bypassPos + n) & (kRing - 1);
    renderReference (buffer, numCh, hostPos, playing);

    // espectro / goniómetro
    int start1, size1, start2, size2;
    scopeFifo.prepareToWrite (n, start1, size1, start2, size2);
    if (size1 > 0)
    {
        std::copy (chans[0], chans[0] + size1, scopeL.begin() + start1);
        std::copy (chans[1], chans[1] + size1, scopeR.begin() + start1);
    }
    if (size2 > 0)
    {
        std::copy (chans[0] + size1, chans[0] + size1 + size2, scopeL.begin() + start2);
        std::copy (chans[1] + size1, chans[1] + size1 + size2, scopeR.begin() + start2);
    }
    scopeFifo.finishedWrite (size1 + size2);
}

int ApogeoProcessor::popScope (float* l, float* r, int maxSamples)
{
    int start1, size1, start2, size2;
    scopeFifo.prepareToRead (maxSamples, start1, size1, start2, size2);
    if (size1 > 0)
    {
        std::copy (scopeL.begin() + start1, scopeL.begin() + start1 + size1, l);
        std::copy (scopeR.begin() + start1, scopeR.begin() + start1 + size1, r);
    }
    if (size2 > 0)
    {
        std::copy (scopeL.begin() + start2, scopeL.begin() + start2 + size2, l + size1);
        std::copy (scopeR.begin() + start2, scopeR.begin() + start2 + size2, r + size1);
    }
    scopeFifo.finishedRead (size1 + size2);
    return size1 + size2;
}

//==============================================================================
void ApogeoProcessor::readBands (std::array<orbita::BandSettings, orbita::EqEngine::kBands>& out) const
{
    for (int b = 0; b < orbita::EqEngine::kBands; ++b)
    {
        const auto& p = bandParams[(size_t) b];
        auto& s = out[(size_t) b];
        s.on = p[0]->load() > 0.5f;
        s.freq = p[1]->load();
        s.gainDb = p[2]->load();
        s.q = p[3]->load();
        s.mode = (orbita::BandMode) juce::jlimit (0, 2, (int) std::lround (p[4]->load()));
        s.dynamic = p[5]->load() > 0.5f;
        s.thresholdDb = p[6]->load();
        s.type = b == 0 ? orbita::BandType::lowShelf
               : (b == orbita::EqEngine::kBands - 1 ? orbita::BandType::highShelf : orbita::BandType::bell);
    }
}

void ApogeoProcessor::readDynamics (orbita::DynamicsSettings& s) const
{
    auto v = [this] (const juce::String& id) { return apvts.getRawParameterValue (id)->load(); };
    s.transOn = v ("tr_on") > 0.5f;
    s.transAttack = v ("tr_att") / 100.0f;
    s.transSustain = v ("tr_sus") / 100.0f;
    s.mbOn = v ("mb_on") > 0.5f;
    s.numBands = 3 + juce::jlimit (0, 2, (int) std::lround (v ("mb_bands")));
    s.midSide = v ("mb_ms") > 0.5f;
    float prev = 30.0f;
    for (int i = 0; i < 4; ++i)
    {
        prev = juce::jmax (v ("xo" + juce::String (i + 1)), prev * 1.25f);   // siempre crecientes
        s.crossovers[(size_t) i] = juce::jmin (prev, 18000.0f);
    }
    for (int b = 0; b < 5; ++b)
    {
        const juce::String p = "m" + juce::String (b + 1) + "_";
        auto& c = s.bands[(size_t) b];
        c.threshold = v (p + "thr");
        c.ratio = v (p + "ratio");
        c.attackMs = v (p + "att");
        c.releaseMs = v (p + "rel");
        c.makeupDb = v (p + "gain");
        c.upwardDb = v (p + "up");
    }
    s.deessOn = v ("ds_on") > 0.5f;
    s.deessFreq = v ("ds_freq");
    s.deessThr = v ("ds_thr");
    s.deessRange = v ("ds_range");
    s.deessWide = v ("ds_wide") > 0.5f;
    s.glueOn = v ("glue_on") > 0.5f;
    s.glue.threshold = v ("glue_thr");
    s.glue.ratio = v ("glue_ratio");
    s.glue.attackMs = v ("glue_att");
    s.glue.releaseMs = v ("glue_rel");
    s.glue.makeupDb = v ("glue_gain");
    s.antiPump = v ("anti_pump") > 0.5f;
    s.mix = v ("dyn_mix") / 100.0f;
}

// Saturación: la rama wet corre sobremuestreada x4; el dry se retrasa la misma latencia
// del sobremuestreo, así se puede prender/apagar (y mezclar) sin clicks ni corrimientos.
void ApogeoProcessor::processSaturation (juce::AudioBuffer<float>& buffer, int numCh)
{
    auto v = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    orbita::SatSettings s;
    s.mode = (orbita::SatMode) juce::jlimit (0, 2, (int) std::lround (v ("sat_mode")));
    s.driveDb = v ("sat_drive");
    s.bandAmount = { v ("sat_low") / 100.0f, v ("sat_mid") / 100.0f, v ("sat_high") / 100.0f };
    s.excite = v ("sat_excite") / 100.0f;
    saturator.setSettings (s);
    const float sub = v ("sat_sub") / 100.0f, mix = v ("sat_mix") / 100.0f;
    const float outGain = juce::Decibels::decibelsToGain (v ("sat_out"));
    satOnSmooth.setTargetValue (v ("sat_on") > 0.5f ? 1.0f : 0.0f);

    const int total = buffer.getNumSamples();
    for (int start = 0; start < total; start += maxBlock)
    {
        const int n = juce::jmin (maxBlock, total - start);
        float* io[2] { buffer.getWritePointer (0, start), buffer.getWritePointer (numCh > 1 ? 1 : 0, start) };
        for (int c = 0; c < 2; ++c)
            satWet.copyFrom (c, 0, io[c], n);

        subHarmonic.process (satWet.getWritePointer (0), satWet.getWritePointer (1), n, sub);
        juce::dsp::AudioBlock<float> block (satWet.getArrayOfWritePointers(), 2, (size_t) n);
        auto up = satOs->processSamplesUp (block);
        const int un = (int) up.getNumSamples();
        saturator.process (up.getChannelPointer (0), up.getChannelPointer (1), un,
                           satUpDry.getWritePointer (0), satUpDry.getWritePointer (1));
        // mezcla paralela en la tasa alta, contra el dry con la misma fase del crossover
        for (int c = 0; c < 2; ++c)
        {
            float* w = up.getChannelPointer ((size_t) c);
            const float* d = satUpDry.getReadPointer (c);
            for (int i = 0; i < un; ++i)
                w[i] = (d[i] + mix * (w[i] - d[i])) * outGain;
        }
        satOs->processSamplesDown (block);

        const int len = satDelay.getNumSamples();
        for (int i = 0; i < n; ++i)
        {
            const float g = satOnSmooth.getNextValue();
            for (int c = 0; c < 2; ++c)
            {
                float* dl = satDelay.getWritePointer (c);
                const float dry = satLatency > 0 ? dl[satDelayPos] : io[c][i];
                dl[satDelayPos] = io[c][i];
                const float wet = satWet.getSample (c, i);
                if (c == 0 || numCh > 1)
                    io[c][i] = dry + g * (wet - dry);
            }
            satDelayPos = (satDelayPos + 1) % len;
        }
    }
}

int ApogeoProcessor::computeLatency() const
{
    int lat = suppressor.getLatency() + dynamics.getLatency() + satLatency;
    if (oversampler != nullptr)
        lat += (int) std::lround (oversampler->getLatencyInSamples()) + lookaheadBase + tpStage.getLatency();
    if (linearActive.load())
        lat += firSize / 2 + linearFir.getLatency();
    return lat;
}

// EQ en M/S. En fase lineal las bandas estáticas van por FIR (convolución) y las dinámicas por SVF.
// El FIR corre siempre en fase lineal (aunque la EQ esté apagada) para que la latencia no cambie.
void ApogeoProcessor::processEq (juce::AudioBuffer<float>& buffer, int numCh)
{
    const int n = buffer.getNumSamples();
    const bool lin = linearActive.load();
    const bool on = eqOn->load() > 0.5f;

    std::array<orbita::BandSettings, orbita::EqEngine::kBands> bands;
    readBands (bands);
    eq.setBands (bands, lin);

    for (int start = 0; start < n; start += maxBlock)
    {
        const int len = juce::jmin (maxBlock, n - start);
        float* l = buffer.getWritePointer (0) + start;
        float* r = numCh > 1 ? buffer.getWritePointer (1) + start : nullptr;
        float* s = r != nullptr ? r : sideScratch.getWritePointer (0);
        if (r == nullptr)
            juce::FloatVectorOperations::clear (s, len);
        else
            for (int i = 0; i < len; ++i)
            {
                const float m = 0.5f * (l[i] + r[i]), d = 0.5f * (l[i] - r[i]);
                l[i] = m;
                r[i] = d;
            }

        if (lin)
        {
            float* chans[2] { l, s };
            juce::dsp::AudioBlock<float> blk (chans, 2, (size_t) len);
            linearFir.process (juce::dsp::ProcessContextReplacing<float> (blk));
        }
        if (on)
            eq.process (l, s, len);

        if (r != nullptr)
            for (int i = 0; i < len; ++i)
            {
                const float m = l[i], d = r[i];
                l[i] = m + d;
                r[i] = m - d;
            }
    }

    // supresor de resonancias (siempre en la cadena: latencia fija)
    suppressor.setParams (resOn->load() > 0.5f, resDepth->load(), resThr->load());
    suppressor.process (buffer.getWritePointer (0), numCh > 1 ? buffer.getWritePointer (1) : buffer.getWritePointer (0), n);
}

// Hilo de mensajes: cambia la latencia al pasar de fase mínima a lineal y rediseña el FIR
// cuando cambian las bandas estáticas.
void ApogeoProcessor::updateLinearPhase()
{
    const bool wantLinear = eqPhase->load() > 0.5f;
    const bool wantSplit = apvts.getRawParameterValue ("mb_on")->load() > 0.5f;
    if (wantLinear != linearActive.load() || wantSplit != dynamics.isSplitActive())
    {
        linearActive.store (wantLinear);
        dynamics.setSplitActive (wantSplit);
        if (oversampler != nullptr)
        {
            const int lat = computeLatency();
            latencySamples.store (lat);
            setLatencySamples (lat);
        }
    }
    if (! wantLinear)
        return;

    std::array<orbita::BandSettings, orbita::EqEngine::kBands> bands;
    readBands (bands);
    const bool on = eqOn->load() > 0.5f;
    const double sr = currentSampleRate.load();

    juce::String key = juce::String (sr) + (on ? "1" : "0");
    for (const auto& b : bands)
        if (b.on && ! b.dynamic)
            key << "|" << (int) b.type << "," << juce::String (b.freq, 1) << "," << juce::String (b.gainDb, 2)
                << "," << juce::String (b.q, 3) << "," << (int) b.mode;
    if (key == lastFirKey)
        return;
    lastFirKey = key;

    const int N = firSize;
    orbita::Fft fft;
    fft.prepare (N);
    std::vector<std::complex<float>> hm ((size_t) N), hs ((size_t) N);
    for (int k = 0; k <= N / 2; ++k)
    {
        const double f = juce::jmax (1.0, k * sr / N);
        double dm = 0.0, ds = 0.0;
        if (on)
            for (const auto& b : bands)
            {
                if (! b.on || b.dynamic) continue;
                const double d = orbita::bandMagnitudeDb (b, f, sr);
                if (b.mode != orbita::BandMode::side) dm += d;
                if (b.mode != orbita::BandMode::mid) ds += d;
            }
        hm[(size_t) k] = { (float) std::pow (10.0, dm / 20.0), 0.0f };
        hs[(size_t) k] = { (float) std::pow (10.0, ds / 20.0), 0.0f };
        if (k > 0 && k < N / 2)
        {
            hm[(size_t) (N - k)] = hm[(size_t) k];
            hs[(size_t) (N - k)] = hs[(size_t) k];
        }
    }
    fft.transform (hm.data(), true);
    fft.transform (hs.data(), true);

    juce::AudioBuffer<float> ir (2, N);
    const double pi = juce::MathConstants<double>::pi;
    for (int i = 0; i < N; ++i)
    {
        const int idx = (i + N / 2) % N;
        const float w = (float) (0.5 - 0.5 * std::cos (2.0 * pi * i / N));
        ir.setSample (0, i, hm[(size_t) idx].real() / (float) N * w);
        ir.setSample (1, i, hs[(size_t) idx].real() / (float) N * w);
    }
    linearFir.loadImpulseResponse (std::move (ir), sr, juce::dsp::Convolution::Stereo::yes,
                                   juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::no);
}

void ApogeoProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void ApogeoProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
        {
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
            // el monitoreo nunca se guarda prendido: evita exportar en mono, con simulador o en delta
            for (auto* id : { "mon_bypass", "mon_mode", "mon_solo", "mon_delta", "mon_sim", "mon_codec" })
                if (auto* p = apvts.getParameter (id))
                    p->setValueNotifyingHost (p->getDefaultValue());
            undoManager.clearUndoHistory();
        }
}

juce::AudioProcessorEditor* ApogeoProcessor::createEditor()
{
    return new ApogeoEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ApogeoProcessor();
}

//==============================================================================
// Analizar y masterizar
//==============================================================================
int ApogeoProcessor::getStyle() const
{
    return juce::jlimit (0, (int) orbita::kStyles.size() - 1, (int) std::lround (apvts.getRawParameterValue ("style")->load()));
}

void ApogeoProcessor::setParam (const juce::String& id, float value)
{
    if (auto* p = apvts.getParameter (id))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->convertTo0to1 (value));
        p->endChangeGesture();
    }
}

void ApogeoProcessor::startAnalysis()
{
    analyzer.enabled.store (false);
    analyzer.clear();
    problems.clear();
    analysis = {};
    analysisSeconds = 0.0;
    inMaxShortTerm = -100.0f;
    analysisState = AnalysisState::listening;
    inResetRequested.store (true);   // picos y loudness de la entrada: solo lo que se escucha ahora
    analyzer.enabled.store (true);
}

void ApogeoProcessor::analysisStep()
{
    if (analysisState != AnalysisState::listening)
        return;
    if (inLoudness.shortTerm.load() > -70.0f)
        inMaxShortTerm = juce::jmax (inMaxShortTerm, inLoudness.shortTerm.load());
    analyzer.pull();
    analysisSeconds = analyzer.secondsWithSignal();
    if (analysisSeconds >= kAnalysisNeeded)
        finishAnalysis();
}

void ApogeoProcessor::finishAnalysis()
{
    if (analysisState != AnalysisState::listening)
        return;
    analyzer.pull();
    analysisSeconds = analyzer.secondsWithSignal();
    if (analysisSeconds < kAnalysisMinimum)
        return;
    analyzer.enabled.store (false);
    analysis = analyzer.compute();
    if (! analysis.valid)
    {
        analysisState = AnalysisState::idle;
        return;
    }
    preAnalysis = apvts.copyState();
    detectProblems();
    applyMaster();
    analysisState = AnalysisState::done;
}

void ApogeoProcessor::undoAnalysis()
{
    if (! preAnalysis.isValid())
        return;
    apvts.replaceState (preAnalysis.createCopy());
    preAnalysis = {};
    analysisState = AnalysisState::idle;
}

namespace
{
    // diferencia promedio (medido - objetivo) entre dos frecuencias, con el objetivo normalizado igual que la medición
    struct Tonal
    {
        std::array<float, orbita::kThirdBands> diff {};

        Tonal (const orbita::TrackAnalyzer::Result& r, const orbita::StyleProfile& st)
        {
            double mean = 0.0; int c = 0;
            std::array<double, orbita::kThirdBands> t {};
            for (int b = 0; b < orbita::kThirdBands; ++b)
            {
                const double f = orbita::thirdCentre (b);
                t[(size_t) b] = orbita::styleCurveDb (st, f);
                if (f >= 100.0 && f <= 8000.0) { mean += t[(size_t) b]; ++c; }
            }
            for (int b = 0; b < orbita::kThirdBands; ++b)
                diff[(size_t) b] = r.loudSpectrum[(size_t) b] - (float) (t[(size_t) b] - mean / c);
        }

        float region (double lo, double hi) const
        {
            double s = 0.0; int c = 0;
            for (int b = 0; b < orbita::kThirdBands; ++b)
            {
                const double f = orbita::thirdCentre (b);
                if (f >= lo && f <= hi) { s += diff[(size_t) b]; ++c; }
            }
            return c > 0 ? (float) (s / c) : 0.0f;
        }
    };

    juce::String dbTxt (float v) { return (v >= 0 ? "+" : "") + juce::String (v, 1) + " dB"; }
}

void ApogeoProcessor::detectProblems()
{
    problems.clear();
    const auto& st = orbita::kStyles[(size_t) getStyle()];
    const Tonal t (analysis, st);
    const auto u = [] (const char* s) { return juce::String::fromUTF8 (s); };

    const struct { double lo, hi; const char* more; const char* less; } regions[] {
        { 25, 60, "Sub muy cargado", "Falta sub" },
        { 70, 160, "Graves de m\xc3\xa1s", "Faltan graves" },
        { 200, 500, "Barro en medios-graves (200-500 Hz)", "Medios-graves flacos" },
        { 800, 2000, "Medios al frente (nasal)", "Medios hundidos" },
        { 2500, 5000, "Presencia dura (2,5-5 kHz)", "Falta presencia" },
        { 8000, 16000, "Agudos filosos / sibilancia", "Falta aire (8-16 kHz)" } };
    for (auto& r : regions)
    {
        const float d = t.region (r.lo, r.hi);
        if (d > 2.5f) problems.add (u (r.more) + " (" + dbTxt (d) + u (" vs estilo)"));
        else if (d < -2.5f) problems.add (u (r.less) + " (" + dbTxt (d) + u (" vs estilo)"));
    }

    // resonancias: un tercio que sobresale de sus vecinos
    for (int b = 2; b < orbita::kThirdBands - 2; ++b)
    {
        const double f = orbita::thirdCentre (b);
        if (f < 250.0 || f > 8000.0) continue;
        const auto& s = analysis.loudSpectrum;
        const float nb = 0.25f * (s[(size_t) b - 2] + s[(size_t) b - 1] + s[(size_t) b + 1] + s[(size_t) b + 2]);
        if (s[(size_t) b] - nb > 3.0f)
        {
            problems.add (u ("Resonancia cerca de ") + (f >= 1000.0 ? juce::String (f / 1000.0, 1) + " kHz" : juce::String ((int) f) + " Hz"));
            break;
        }
    }

    const float plr = inTruePeak.truePeakDb() - inLoudness.integrated.load();
    if (inLoudness.integrated.load() > -60.0f && plr < 7.0f)
        problems.add (u ("La mezcla ya viene muy comprimida (PLR ") + juce::String (plr, 1) + u (" dB): el master va a empujar poco"));
    if (inTruePeak.samplePeakDb() > -0.1f)
        problems.add (u ("La mezcla llega clipeando (pico ") + juce::String (inTruePeak.samplePeakDb(), 1) + u (" dBFS): baj\xc3\xa1 el master de la mezcla"));
    if (inLoudness.integrated.load() > -60.0f && inLoudness.integrated.load() < -28.0f)
        problems.add (u ("Mezcla muy baja (") + juce::String (inLoudness.integrated.load(), 1) + u (" LUFS): se corrige con la ganancia de entrada"));
    if (analysis.sideRatio > 0.6f)
        problems.add (u ("Imagen muy ancha: riesgo de perder cosas en mono"));
    if (stereo.lowCorrelation.load() < 0.5f)
        problems.add (u ("Graves con mucho side o fase dudosa: se ponen en mono"));
    if (std::abs (dcOffset[0].load()) > 0.002f || std::abs (dcOffset[1].load()) > 0.002f)
        problems.add (u ("DC en la mezcla: se quita en la entrada"));
    if (problems.isEmpty())
        problems.add (u ("Sin problemas grandes: el master va a ser liviano"));
}

void ApogeoProcessor::applyMaster()
{
    const auto& st = orbita::kStyles[(size_t) getStyle()];
    const Tonal t (analysis, st);

    // Orden: 1) gain staging, 2) corrección (EQ, dinámica), 3) color (saturación), 4) estéreo,
    // 5) volumen al final (clipper + limitador). El loudness se busca solo en el último paso.
    setParam ("chain_order", 0.0f);

    // 1 · Entrada: sin DC, subsónico suave y picos llevados a -6 dBTP (ni muy fuerte ni muy bajo)
    setParam ("dc_on", 1.0f);
    setParam ("sub_on", 1.0f);
    setParam ("sub_freq", 20.0f);
    const float oldIn = inGain->load();
    float newIn = oldIn;
    const float rawPeak = inTruePeak.truePeakDb();
    if (rawPeak > -70.0f)
        newIn = juce::jlimit (-18.0f, 18.0f, std::round ((kStagingPeakDb - rawPeak) * 10.0f) / 10.0f);
    setParam ("in_gain", newIn);
    setParam ("in_auto", 0.0f);
    const float stagingDelta = newIn - oldIn;   // el análisis se midió con la ganancia anterior
    stagedPeakDb = rawPeak > -70.0f ? rawPeak + newIn : -100.0f;

    // EQ tonal: corrige hacia la curva del estilo, al 60 % y con límites chicos (respeta la mezcla)
    setParam ("eq_on", 1.0f);
    setParam ("eq_phase", 0.0f);
    const struct { float freq, q; double lo, hi; } bands[6] {
        { 80.0f, 0.7f, 20, 110 }, { 220.0f, 1.0f, 160, 320 }, { 450.0f, 1.0f, 320, 640 },
        { 2500.0f, 0.9f, 1800, 3600 }, { 5000.0f, 1.0f, 4000, 7000 }, { 11000.0f, 0.7f, 8000, 18000 } };
    for (int b = 0; b < 6; ++b)
    {
        const float d = t.region (bands[b].lo, bands[b].hi);
        const float g = juce::jlimit (-4.0f, 3.0f, -0.6f * d);
        const bool on = std::abs (g) >= 0.5f;
        setParam (bandParam (b, "on"), on ? 1.0f : 0.0f);
        setParam (bandParam (b, "freq"), bands[b].freq);
        setParam (bandParam (b, "q"), bands[b].q);
        setParam (bandParam (b, "gain"), on ? std::round (g * 10.0f) / 10.0f : 0.0f);
        setParam (bandParam (b, "mode"), 0.0f);
        setParam (bandParam (b, "dyn"), 0.0f);
    }

    // Supresor solo si se detectó una resonancia
    const bool res = problems.joinIntoString ("|").contains ("Resonancia");
    setParam ("res_on", res ? 1.0f : 0.0f);
    setParam ("res_depth", 3.0f);
    setParam ("res_thr", 6.0f);

    // Dinámica: glue suave calibrado al nivel de los drops; de-esser si hay agudos filosos
    const float level = analysis.maxRmsDb + stagingDelta;   // nivel (pico de seno equivalente) de las partes fuertes, ya con la entrada ajustada
    const float ratio = st.glueRatio;
    setParam ("glue_on", 1.0f);
    setParam ("glue_ratio", ratio);
    setParam ("glue_thr", juce::jlimit (-40.0f, 0.0f, level - st.glueGr * ratio / (ratio - 1.0f)));
    setParam ("glue_att", 30.0f);
    setParam ("glue_rel", 250.0f);
    setParam ("glue_gain", 0.0f);
    setParam ("anti_pump", 1.0f);
    setParam ("dyn_mix", 100.0f);
    setParam ("mb_on", 0.0f);
    setParam ("tr_on", 0.0f);
    const bool harsh = t.region (6000, 12000) > 2.0f;
    setParam ("ds_on", harsh ? 1.0f : 0.0f);
    setParam ("ds_freq", 7000.0f);
    setParam ("ds_thr", juce::jlimit (-50.0f, 0.0f, level - 16.0f));
    setParam ("ds_range", 3.0f);

    // Color: saturación del estilo, moderada (nunca se usa para ganar volumen); si falta aire, un poco de exciter
    setParam ("sat_on", 1.0f);
    setParam ("sat_mode", (float) st.satMode);
    setParam ("sat_drive", juce::jmin (kMaxAutoSatDrive, 0.5f * st.satDrive));
    setParam ("sat_low", 50.0f);
    setParam ("sat_mid", 100.0f);
    setParam ("sat_high", 70.0f);
    setParam ("sat_excite", t.region (8000, 16000) < -2.0f ? 25.0f : 0.0f);
    setParam ("sat_sub", 0.0f);
    setParam ("sat_mix", 100.0f);
    setParam ("sat_out", 0.0f);

    // Estéreo: graves mono, agudos del estilo; si la imagen es muy ancha, se cuida la mono
    setParam ("st_on", 1.0f);
    setParam ("st_mono", 1.0f);
    setParam ("st_mono_freq", st.monoFreq);
    setParam ("st_w_low", 100.0f);
    setParam ("st_w_mid", analysis.sideRatio > 0.6f ? 90.0f : 100.0f);
    setParam ("st_w_high", analysis.sideRatio > 0.6f ? 100.0f : st.widthHigh);
    setParam ("st_corr", analysis.sideRatio > 0.6f ? 1.0f : 0.0f);
    setParam ("st_corr_min", 0.0f);

    // 5 · Volumen, al final: objetivo del estilo con auto loudness. El empuje inicial se calcula para
    // quedar un poco por DEBAJO del objetivo y sin pasar los límites de distorsión (picos a -6 dBTP
    // + empuje <= techo + reducción "suave"); el auto loudness termina de acercarlo, siempre limpio.
    setParam ("target", (float) st.targetIndex);
    setParam ("ceiling", -1.0f);
    setParam ("clip_on", 1.0f);
    setParam ("clip_mode", 0.0f);
    setParam ("clip_thr", 1.5f);
    setParam ("release", st.limiterRelease);
    {
        float d = 0.0f;
        if (inMaxShortTerm > -70.0f)
        {
            const float loudAfterStaging = inMaxShortTerm + newIn;   // corto plazo de los drops, ya con la entrada ajustada
            d = getTargetLufs() - loudAfterStaging - 2.0f;           // 2 dB de margen: se acerca desde abajo
        }
        const float clean = -1.0f - kStagingPeakDb;   // picos al techo antes de EQ/compresión: sin reducción todavía
        d = juce::jlimit (0.0f, clean, d);
        setParam ("drive", std::round (d * 10.0f) / 10.0f);
    }
    setParam ("loud_on", 1.0f);
    setParam ("loud_auto", 1.0f);
    loudAutoRestart.store (true);   // el auto loudness espera a medir la cadena nueva antes de tocar el empuje
    requestMeterReset();
}

//==============================================================================
// Referencia
//==============================================================================
ApogeoProcessor::~ApogeoProcessor()
{
    stopTimer();
    copiloto.reset();   // corta el pedido en curso a la API
    alive->store (false);
    loader.removeAllJobs (true, 10000);
}

std::unique_ptr<ApogeoProcessor::ReferenceTrack> ApogeoProcessor::analyseReference (const juce::AudioBuffer<float>& audio,
                                                                                   double sampleRate, const juce::String& name)
{
    auto ref = std::make_unique<ReferenceTrack>();
    ref->name = name;
    ref->sampleRate = sampleRate;
    const int n = audio.getNumSamples();
    const float* l = audio.getReadPointer (0);
    const float* r = audio.getReadPointer (audio.getNumChannels() > 1 ? 1 : 0);

    ref->l.resize ((size_t) n);
    ref->r.resize ((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        ref->l[(size_t) i] = (juce::int16) juce::jlimit (-32767, 32767, (int) std::lround (l[i] * 32767.0f));
        ref->r[(size_t) i] = (juce::int16) juce::jlimit (-32767, 32767, (int) std::lround (r[i] * 32767.0f));
    }

    orbita::LoudnessMeter lm;
    lm.prepare (sampleRate);
    orbita::TruePeakMeter tp;
    tp.reset();
    auto an = std::make_unique<orbita::TrackAnalyzer>();
    an->prepare (sampleRate);
    an->enabled.store (true);
    for (int start = 0; start < n; start += 4096)
    {
        const int len = juce::jmin (4096, n - start);
        const float* ch[2] { l + start, r + start };
        lm.process (ch, 2, len);
        tp.process (ch, 2, len);
        an->push (ch[0], ch[1], len);
        an->pull();
    }
    const auto res = an->compute();
    ref->lufs = lm.integrated.load();
    ref->lra = lm.lra.load();
    ref->truePeak = tp.truePeakDb();
    ref->sideRatio = res.sideRatio;
    ref->spectrum = res.loudSpectrum;
    return ref;
}

void ApogeoProcessor::loadReferenceFile (const juce::File& f)
{
    if (refLoading.exchange (true))
        return;
    refError = {};
    auto flag = alive;
    loader.addJob ([this, f, flag]
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (f));
        std::unique_ptr<ReferenceTrack> ref;
        juce::String err;
        if (reader == nullptr)
            err = juce::String::fromUTF8 ("No pude abrir el archivo (us\xc3\xa1 WAV, AIFF, FLAC, MP3 u OGG)");
        else
        {
            const auto maxLen = (juce::int64) (reader->sampleRate * 60.0 * 8.0);   // hasta 8 minutos
            const int len = (int) juce::jmin (reader->lengthInSamples, maxLen);
            juce::AudioBuffer<float> buf (2, juce::jmax (1, len));
            buf.clear();
            reader->read (&buf, 0, len, 0, true, true);
            if (len < (int) (reader->sampleRate * 10.0))
                err = juce::String::fromUTF8 ("La referencia es muy corta (m\xc3\xadnimo 10 s)");
            else
                ref = analyseReference (buf, reader->sampleRate, f.getFileNameWithoutExtension());
        }
        auto* raw = ref.release();
        juce::MessageManager::callAsync ([this, flag, raw, err]
        {
            std::unique_ptr<ReferenceTrack> owned (raw);
            if (! flag->load())
                return;
            refLoading.store (false);
            refError = err;
            if (owned != nullptr)
                installReference (std::move (owned));
        });
    });
}

void ApogeoProcessor::installReference (std::unique_ptr<ReferenceTrack> r)
{
    refAudio.store (r.get());
    if (reference != nullptr)
        retired.push_back (std::move (reference));
    retiredAtBlock = blockCounter.load();
    retiredAtMs = juce::Time::getMillisecondCounterHiRes();
    reference = std::move (r);
    refError = {};
}

void ApogeoProcessor::referenceTimer()
{
    // libera referencias viejas cuando el audio ya no puede estar leyéndolas
    if (! retired.empty())
    {
        const bool blocksPassed = blockCounter.load() - retiredAtBlock >= 2;
        const bool stalled = juce::Time::getMillisecondCounterHiRes() - retiredAtMs > 2000.0;
        if (blocksPassed || stalled)
            retired.clear();
    }
    // ganancia para escuchar la referencia al mismo loudness que el master
    if (auto* r = reference.get())
    {
        float master = loudness.integrated.load();
        if (master < -60.0f) master = loudness.shortTerm.load();
        refGainDb.store (master > -60.0f ? juce::jlimit (-24.0f, 24.0f, master - r->lufs) : 0.0f);
    }
    // bypass igualado: la entrada se escucha al mismo loudness (corto plazo) que la salida
    const float o = loudness.shortTerm.load(), in = inLoudness.shortTerm.load();
    bypassGainDb.store (o > -60.0f && in > -60.0f ? juce::jlimit (-24.0f, 24.0f, o - in) : 0.0f);
}

void ApogeoProcessor::renderReference (juce::AudioBuffer<float>& buffer, int numCh, juce::int64 hostPos, bool playing)
{
    auto* ref = refAudio.load();
    refMix.setTargetValue (refListen.load() && ref != nullptr ? 1.0f : 0.0f);
    if (! refMix.isSmoothing() && refMix.getCurrentValue() <= 0.0f)
        return;
    const int n = buffer.getNumSamples();
    if (ref == nullptr || ref->length() == 0)
    {
        for (int ch = 0; ch < numCh; ++ch)
            buffer.applyGainRamp (ch, 0, n, 1.0f - refMix.getCurrentValue(), 1.0f - refMix.getTargetValue());
        refMix.skip (n);
        return;
    }

    // sigue la posición de Ableton (en loop sobre la referencia); si no hay posición, avanza sola
    const double ratio = ref->sampleRate / juce::jmax (1.0, currentSampleRate.load());
    if (hostPos >= 0 && playing)
        refPos = hostPos;
    const float g = juce::Decibels::decibelsToGain (refGainDb.load()) / 32767.0f;
    const double len = (double) ref->length();
    float* out[2] { buffer.getWritePointer (0), buffer.getWritePointer (numCh > 1 ? 1 : 0) };
    for (int i = 0; i < n; ++i)
    {
        const double p = std::fmod ((double) (refPos + i) * ratio, len - 1.0);
        const int i0 = (int) p;
        const float fr = (float) (p - i0);
        const float rl = (ref->l[(size_t) i0] + fr * (ref->l[(size_t) i0 + 1] - ref->l[(size_t) i0])) * g;
        const float rr = (ref->r[(size_t) i0] + fr * (ref->r[(size_t) i0 + 1] - ref->r[(size_t) i0])) * g;
        const float m = refMix.getNextValue();
        out[0][i] += m * (rl - out[0][i]);
        if (numCh > 1)
            out[1][i] += m * (rr - out[1][i]);
    }
    if (playing || hostPos < 0)
        refPos += n;
}

namespace
{
    // diferencia promedio (mezcla - referencia) en una región
    float refRegion (const orbita::TrackAnalyzer::Result& mix, const ApogeoProcessor::ReferenceTrack& ref, double lo, double hi)
    {
        double s = 0.0; int c = 0;
        for (int b = 0; b < orbita::kThirdBands; ++b)
        {
            const double f = orbita::thirdCentre (b);
            if (f >= lo && f <= hi) { s += mix.loudSpectrum[(size_t) b] - ref.spectrum[(size_t) b]; ++c; }
        }
        return c > 0 ? (float) (s / c) : 0.0f;
    }
}

// Las igualaciones usan el análisis de la mezcla (hay que analizar primero) y no tocan lo demás.
bool ApogeoProcessor::matchTone()
{
    auto* ref = reference.get();
    if (ref == nullptr || ! analysis.valid)
        return false;
    setParam ("eq_on", 1.0f);
    const struct { float freq, q; double lo, hi; } bands[6] {
        { 80.0f, 0.7f, 20, 110 }, { 220.0f, 1.0f, 160, 320 }, { 450.0f, 1.0f, 320, 640 },
        { 2500.0f, 0.9f, 1800, 3600 }, { 5000.0f, 1.0f, 4000, 7000 }, { 11000.0f, 0.7f, 8000, 18000 } };
    for (int b = 0; b < 6; ++b)
    {
        const float g = juce::jlimit (-5.0f, 4.0f, -0.7f * refRegion (analysis, *ref, bands[b].lo, bands[b].hi));
        const bool on = std::abs (g) >= 0.5f;
        setParam (bandParam (b, "on"), on ? 1.0f : 0.0f);
        setParam (bandParam (b, "freq"), bands[b].freq);
        setParam (bandParam (b, "q"), bands[b].q);
        setParam (bandParam (b, "gain"), on ? std::round (g * 10.0f) / 10.0f : 0.0f);
        setParam (bandParam (b, "dyn"), 0.0f);
    }
    return true;
}

bool ApogeoProcessor::matchWidth()
{
    auto* ref = reference.get();
    if (ref == nullptr || ! analysis.valid || analysis.sideRatio < 1.0e-6f)
        return false;
    const float w = juce::jlimit (0.6f, 1.6f, std::sqrt (ref->sideRatio / analysis.sideRatio));
    setParam ("st_on", 1.0f);
    setParam ("st_w_mid", std::round (100.0f * w));
    setParam ("st_w_high", std::round (100.0f * juce::jlimit (0.6f, 1.8f, w * 1.05f)));
    return true;
}

bool ApogeoProcessor::matchDynamics()
{
    auto* ref = reference.get();
    if (ref == nullptr || ! analysis.valid)
        return false;
    // la referencia más densa (PLR menor) -> más glue; más abierta -> menos
    const float refPlr = ref->truePeak - ref->lufs;
    const float mixPlr = inTruePeak.truePeakDb() - inLoudness.integrated.load();
    const float wantGr = juce::jlimit (0.5f, 4.0f, 1.5f + 0.5f * (mixPlr - refPlr - 4.0f));
    const float ratio = 2.0f;
    setParam ("glue_on", 1.0f);
    setParam ("glue_ratio", ratio);
    setParam ("glue_thr", juce::jlimit (-40.0f, 0.0f, analysis.maxRmsDb - wantGr * ratio / (ratio - 1.0f)));
    setParam ("ceiling", juce::jlimit (-3.0f, -0.3f, std::round (ref->truePeak * 10.0f) / 10.0f));
    return true;
}

void ApogeoProcessor::matchLoudness()
{
    if (reference == nullptr)
        return;
    setParam ("target", (float) (apogeo::kTargets.size() - 1));
    setParam ("loud_on", 1.0f);
    setParam ("loud_auto", 1.0f);
}

void ApogeoProcessor::matchAll()
{
    matchTone();
    matchWidth();
    matchDynamics();
    matchLoudness();
}

//==============================================================================
// Cadena, delta, monitoreo
//==============================================================================
void ApogeoProcessor::runStage (int stage, juce::AudioBuffer<float>& buffer, int numCh)
{
    const int n = buffer.getNumSamples();
    switch (stage)
    {
        case 0:
            processEq (buffer, numCh);
            break;
        case 1:
        {
            orbita::DynamicsSettings ds;
            readDynamics (ds);
            dynamics.setSettings (ds);
            dynamics.process (buffer.getWritePointer (0), numCh > 1 ? buffer.getWritePointer (1) : buffer.getWritePointer (0), n);
            break;
        }
        case 2:
            processSaturation (buffer, numCh);
            break;
        case 3:
            // Estéreo (latencia 0). Apagado NO toca la señal (sus cruces de banda corren la fase de los graves);
            // al prender o apagar hace un fundido corto contra la señal seca, sin clicks.
            if (numCh > 1)
            {
                auto v = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
                stOnSmooth.setTargetValue (v ("st_on") > 0.5f ? 1.0f : 0.0f);
                if (! stOnSmooth.isSmoothing() && stOnSmooth.getTargetValue() < 0.5f)
                {
                    if (! stereoIdle) { stereo.reset(); stereoIdle = true; }
                    break;
                }
                stereoIdle = false;
                orbita::StereoSettings ss;
                ss.lowSplit = v ("st_mono_freq");
                ss.highSplit = v ("st_high_freq");
                ss.monoBass = v ("st_mono") > 0.5f;
                ss.width = { v ("st_w_low") / 100.0f, v ("st_w_mid") / 100.0f, v ("st_w_high") / 100.0f };
                ss.corrFix = v ("st_corr") > 0.5f;
                ss.corrMin = v ("st_corr_min") / 100.0f;
                stereo.setSettings (ss);
                for (int start = 0; start < n; start += maxBlock)
                {
                    const int len = juce::jmin (maxBlock, n - start);
                    float* l = buffer.getWritePointer (0) + start;
                    float* r = buffer.getWritePointer (1) + start;
                    stDry.copyFrom (0, 0, l, len);
                    stDry.copyFrom (1, 0, r, len);
                    stereo.process (l, r, len);
                    const float* dl = stDry.getReadPointer (0);
                    const float* dr = stDry.getReadPointer (1);
                    for (int i = 0; i < len; ++i)
                    {
                        const float g = stOnSmooth.getNextValue();
                        l[i] = dl[i] + g * (l[i] - dl[i]);
                        r[i] = dr[i] + g * (r[i] - dr[i]);
                    }
                }
            }
            break;
        default:
            break;
    }
}

int ApogeoProcessor::stageLatency (int stage) const
{
    switch (stage)
    {
        case 0: return suppressor.getLatency() + (linearActive.load() ? firSize / 2 + linearFir.getLatency() : 0);
        case 1: return dynamics.getLatency();
        case 2: return satLatency;
        case 4: return oversampler != nullptr ? (int) std::lround (oversampler->getLatencyInSamples()) + lookaheadBase + tpStage.getLatency() : 0;
        default: return 0;
    }
}

void ApogeoProcessor::deltaBegin (const juce::AudioBuffer<float>& buffer, int numCh)
{
    const int n = buffer.getNumSamples();
    for (int ch = 0; ch < 2; ++ch)
    {
        const float* x = buffer.getReadPointer (numCh > 1 ? ch : 0);
        float* ring = deltaRing.getWritePointer (ch);
        for (int i = 0; i < n; ++i) ring[(deltaPos + i) & (kRing - 1)] = x[i];
    }
}

void ApogeoProcessor::deltaEnd (const juce::AudioBuffer<float>& buffer, int numCh, int latency)
{
    const int n = buffer.getNumSamples();
    if (n > deltaOut.getNumSamples() || latency >= kRing - n)
        return;
    for (int ch = 0; ch < 2; ++ch)
    {
        const float* y = buffer.getReadPointer (numCh > 1 ? ch : 0);
        const float* ring = deltaRing.getReadPointer (ch);
        float* out = deltaOut.getWritePointer (ch);
        for (int i = 0; i < n; ++i)
            out[i] = y[i] - ring[(deltaPos + i - latency) & (kRing - 1)];
    }
    deltaValid = true;
}

void ApogeoProcessor::renderMonitoring (juce::AudioBuffer<float>& buffer, int numCh)
{
    auto v = [this] (const char* id) { return (int) std::lround (apvts.getRawParameterValue (id)->load()); };
    const int n = buffer.getNumSamples();
    const bool byp = v ("mon_bypass") > 0;
    const int mode = v ("mon_mode"), solo = v ("mon_solo"), sim = v ("mon_sim"), codec = v ("mon_codec");
    float* out[2] { buffer.getWritePointer (0), buffer.getWritePointer (numCh > 1 ? 1 : 0) };

    bypassGain.setTargetValue (juce::Decibels::decibelsToGain (bypassGainDb.load()));
    if (byp)
    {
        // la entrada sin procesar, alineada con la latencia total y al mismo loudness que la salida
        const int lat = latencySamples.load();
        for (int i = 0; i < n; ++i)
        {
            const float g = bypassGain.getNextValue();
            for (int ch = 0; ch < numCh; ++ch)
                out[ch][i] = bypassRing.getSample (ch, (bypassPos + i - lat) & (kRing - 1)) * g;
        }
    }
    else
    {
        bypassGain.skip (n);
        if (deltaValid)
            for (int ch = 0; ch < numCh; ++ch)
                buffer.copyFrom (ch, 0, deltaOut, ch, 0, n);
    }

    if (numCh > 1 && monitor.isActive (mode, solo, sim, codec))
        monitor.process (out[0], out[1], n, mode, solo, sim, codec);
    if (codec > 0)
    {
        const float* c[2] { out[0], out[1] };
        codecPeak.process (c, numCh, n);
    }
    // seguridad: lo que se escucha nunca pasa de 0 dBFS
    for (int ch = 0; ch < numCh; ++ch)
        juce::FloatVectorOperations::clip (out[ch], out[ch], -1.0f, 1.0f, n);
}

bool ApogeoProcessor::isMonitoring() const
{
    auto v = [this] (const char* id) { return std::lround (apvts.getRawParameterValue (id)->load()); };
    return v ("mon_bypass") > 0 || v ("mon_mode") > 0 || v ("mon_solo") > 0 || v ("mon_delta") > 0
        || v ("mon_sim") > 0 || v ("mon_codec") > 0 || refListen.load();
}

juce::String ApogeoProcessor::monitoringDescription() const
{
    juce::StringArray s;
    for (auto* id : { "mon_bypass", "mon_mode", "mon_solo", "mon_delta", "mon_sim", "mon_codec" })
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (apvts.getParameter (id)))
            if (std::lround (apvts.getRawParameterValue (id)->load()) > 0)
                s.add (std::string_view (id) == "mon_bypass" ? juce::String ("bypass igualado") : p->getCurrentValueAsText());
    if (refListen.load()) s.add ("referencia");
    return s.joinIntoString (", ");
}

void ApogeoProcessor::resetDsp()
{
    eq.reset();
    suppressor.reset();
    dynamics.reset();
    saturator.reset();
    subHarmonic.reset();
    stereo.reset();
    monitor.reset();
    dither.reset();
    if (oversampler != nullptr) oversampler->reset();
    if (satOs != nullptr) satOs->reset();
    linearFir.reset();
}

//==============================================================================
// COPILOTO (Etapa 3)
//==============================================================================
namespace
{
juce::String db1 (float v) { return v < -70.0f ? juce::String::fromUTF8 ("sin se\xc3\xb1" "al") : juce::String (v, 1); }
}

orbita::copiloto::Engine& ApogeoProcessor::getCopiloto()
{
    if (copiloto == nullptr)
    {
        orbita::copiloto::Host h;
        h.role = juce::String::fromUTF8 (
            "Est\xc3\xa1s dentro de APOGEO, el plugin de mastering (Etapa 1). Va en una sola pista de Ableton con la mezcla ya exportada. "
            "Cadena: ENTRADA (ganancia, continua, subs\xc3\xb3nico) -> EQ de 6 bandas con supresor de resonancias -> DIN\xc3\x81MICA "
            "(multibanda, glue, transientes, de-esser) -> SATURACI\xc3\x93N (cinta, v\xc3\xa1lvula o transistor por banda) -> EST\xc3\x89REO "
            "(ancho por banda, graves en mono, correcci\xc3\xb3n de correlaci\xc3\xb3n) -> LOUDNESS (empuje, clipper y limitador con techo de true peak, "
            "loudness autom\xc3\xa1tico) -> SALIDA (dither). "
            "Busc\xc3\xa1 un master competitivo y limpio sin cambiar la mezcla: en mastering los movimientos son chicos "
            "(EQ de \xc2\xb1" "0,5 a 2 dB, pocas dB de reducci\xc3\xb3n). Si el pedido es de mezcla (por ejemplo, subir solo la voz), "
            "explic\xc3\xa1 que en un master se puede acercar con EQ o din\xc3\xa1mica, pero que lo ideal es hacerlo en SATELITE.\n"
            "REGLAS DE MASTERING (obligatorias):\n"
            "1) Gain staging primero: la entrada tiene que tener picos cerca de -6 dBTP antes de cualquier proceso (in_gain). "
            "Si no lo est\xc3\xa1, APOGEO la ajusta solo antes de aplicar tus cambios.\n"
            "2) Orden: primero correcci\xc3\xb3n (EQ, din\xc3\xa1mica), despu\xc3\xa9s color (saturaci\xc3\xb3n) y al final volumen (clipper y limitador).\n"
            "3) El volumen se cambia con el objetivo (target) y el loudness autom\xc3\xa1tico (loud_auto), que nunca pasa los l\xc3\xadmites de distorsi\xc3\xb3n. "
            "No uses el empuje (drive) para ganar volumen de golpe; con loudness autom\xc3\xa1tico prendido el empuje lo maneja APOGEO.\n"
            "4) Saturaci\xc3\xb3n con moderaci\xc3\xb3n: sat_drive entre 0 y 3 dB, y nunca para ganar volumen.\n"
            "5) L\xc3\xadmites de distorsi\xc3\xb3n: el limitador no deber\xc3\xad" "a reducir m\xc3\xa1s de 3 dB ni el clipper m\xc3\xa1s de 1,5 dB. "
            "Si con eso no se llega al objetivo, decilo en vez de forzarlo. Unos segundos despu\xc3\xa9s de cada cambio tuyo APOGEO mide "
            "y lo deshace solo si el limitador pasa 4 dB o el clipper 2,5 dB; vas a recibir esa medici\xc3\xb3n en el pr\xc3\xb3ximo pedido.\n"
            "6) El primer cambio tiene que dar un master prolijo: mejor quedarse corto que exagerar.");
        h.context = [this] { return copilotoContext(); };
        h.catalog = [this] { return copilotoCatalog(); };
        h.apply = [this] (const std::vector<orbita::copiloto::Applied>& changes, const juce::String& label)
        {
            // gain staging primero: si la entrada no está cerca de -6 dBTP, se ajusta en el mismo paso (y se deshace junto)
            auto all = changes;
            stagedBeforeCopiloto = {};
            bool touchesIn = false;
            for (auto& c : changes) touchesIn = touchesIn || c.id == "in_gain" || c.id == "in_auto";
            const float rawPeak = inTruePeak.truePeakDb(), cur = inGain->load();
            if (! touchesIn && inAuto->load() < 0.5f && rawPeak > -70.0f && std::abs (rawPeak + cur - kStagingPeakDb) > 3.0f)
            {
                orbita::copiloto::Applied a;
                a.id = "in_gain"; a.name = "Input Gain"; a.unit = "dB";
                a.before = cur;
                a.after = juce::jlimit (-18.0f, 18.0f, std::round ((kStagingPeakDb - rawPeak) * 10.0f) / 10.0f);
                a.reason = "gain staging";
                all.insert (all.begin(), a);
                stagedBeforeCopiloto = juce::String (cur, 1) + juce::String::fromUTF8 (" \xe2\x86\x92 ") + juce::String (a.after, 1) + " dB";
            }
            undoManager.beginNewTransaction (label);
            const bool ok = copilotoHistory.apply (apvts, all);
            undoManager.beginNewTransaction();
            return ok;
        };
        h.undo = [this] { watch.active = false; return copilotoHistory.undo (apvts); };
        h.applied = [this] (int lineId) { startWatch (lineId); };
        copiloto = std::make_unique<orbita::copiloto::Engine> (std::move (h));
    }
    return *copiloto;
}

std::vector<orbita::copiloto::ParamInfo> ApogeoProcessor::copilotoCatalog()
{
    orbita::copiloto::CatalogRules rules;
    const bool autoLoud = loudAuto->load() > 0.5f;
    rules.allow = [autoLoud] (const juce::String& id)
    {
        if (id.startsWith ("mon_") || id.startsWith ("pol_")) return false;   // monitoreo e inversión de polaridad: solo a mano
        if (id == "drive" && autoLoud) return false;                          // con loudness automático el empuje lo maneja APOGEO
        return true;
    };
    rules.adjust = [] (orbita::copiloto::ParamInfo& p)
    {
        // ninguna banda de EQ se mueve más de ±6 dB
        if (p.id.length() == 7 && p.id.startsWith ("b") && p.id.endsWith ("_gain")) { p.min = -6.0f; p.max = 6.0f; }
        if (p.id == "ceiling") p.max = -0.1f;
        if (p.id == "drive") { p.max = 12.0f; p.maxStep = 3.0f; }        // el volumen sube de a poco
        if (p.id == "sat_drive") { p.max = 6.0f; p.maxStep = 2.0f; }     // saturación moderada
        if (p.id == "in_gain") p.min = -18.0f, p.max = 18.0f;
        if (p.id == "clip_thr") p.maxStep = 1.5f;
    };
    return orbita::copiloto::catalogFromApvts (apvts, rules);
}

juce::String ApogeoProcessor::meterSummary() const
{
    const auto u = [] (const char* s) { return juce::String::fromUTF8 (s); };
    juce::String s;
    s << "corto plazo " << db1 (loudness.shortTerm.load()) << u (" LUFS \xc2\xb7 integrado ") << db1 (loudness.integrated.load())
      << u (" LUFS \xc2\xb7 true peak ") << db1 (truePeak.truePeakDb()) << u (" dBTP \xc2\xb7 limitador ")
      << juce::String (grRecentDb.load(), 1) << u (" dB \xc2\xb7 clipper ") << juce::String (clipRecentDb.load(), 1) << " dB";
    return s;
}

// Vigilancia después de un cambio de COPILOTO (hilo de mensajes, 4 veces por segundo)
void ApogeoProcessor::startWatch (int lineId)
{
    if (copiloto == nullptr) return;
    if (watch.active)   // el cambio anterior todavía no se había medido
        copiloto->updateLine (watch.lineId, [] (orbita::copiloto::Line& l)
        {
            l.details.removeString (juce::String::fromUTF8 ("Midiendo el resultado\xe2\x80\xa6 (dale play)"));
            l.details.add (juce::String::fromUTF8 ("Sin medir: lleg\xc3\xb3 otro cambio antes."));
        });
    watch = {};
    watch.active = true;
    watch.lineId = lineId;
    watch.since = watch.lastTick = nowMs();
    watch.lastBlocks = blockCounter.load();
    watch.baseLim = grRecentDb.load();
    watch.baseClip = clipRecentDb.load();
    const auto staged = stagedBeforeCopiloto;
    copiloto->updateLine (lineId, [staged] (orbita::copiloto::Line& l)
    {
        if (staged.isNotEmpty())
            l.details.add (juce::String::fromUTF8 ("Gain staging primero: entrada ") + staged + juce::String::fromUTF8 (" (picos a -6 dBTP)."));
        l.details.add (juce::String::fromUTF8 ("Midiendo el resultado\xe2\x80\xa6 (dale play)"));
    });
}

void ApogeoProcessor::watchStep()
{
    if (! watch.active || copiloto == nullptr) return;
    const auto u = [] (const char* s) { return juce::String::fromUTF8 (s); };

    // ¿el cambio sigue aplicado? (si el productor lo deshizo, no hay nada que medir)
    bool still = false;
    for (auto& l : copiloto->getLines())
        if (l.id == watch.lineId) still = ! l.undone && l.applied;
    if (! still) { watch.active = false; return; }

    const double now = nowMs();
    const int blocks = blockCounter.load();
    const bool playing = blocks != watch.lastBlocks && loudness.shortTerm.load() > -70.0f;
    if (playing) watch.measuredMs += now - watch.lastTick;
    watch.lastTick = now;
    watch.lastBlocks = blocks;
    if (! playing) return;
    if (watch.measuredMs > 750.0)   // el primer instante todavía es el sonido de antes
    {
        watch.maxLim = juce::jmax (watch.maxLim, grRecentDb.load());
        watch.maxClip = juce::jmax (watch.maxClip, clipRecentDb.load());
    }
    if (watch.measuredMs < 4000.0) return;

    watch.active = false;
    const auto summary = meterSummary();
    const bool limOver = watch.maxLim > kLimiterMaxDb && watch.maxLim > watch.baseLim + 0.5f;
    const bool clipOver = watch.maxClip > kClipMaxDb && watch.maxClip > watch.baseClip + 0.5f;
    const juce::String peaks = u ("m\xc3\xa1ximos: limitador ") + juce::String (watch.maxLim, 1) + u (" dB, clipper ") + juce::String (watch.maxClip, 1) + " dB";
    const juce::String measuring = u ("Midiendo el resultado\xe2\x80\xa6 (dale play)");

    if (limOver || clipOver)
    {
        copilotoHistory.undo (apvts);
        juce::String why = limOver ? u ("el limitador lleg\xc3\xb3 a ") + juce::String (watch.maxLim, 1) + u (" dB (m\xc3\xa1ximo 4)")
                                   : u ("el clipper lleg\xc3\xb3 a ") + juce::String (watch.maxClip, 1) + u (" dB (m\xc3\xa1ximo 2,5)");
        copiloto->updateLine (watch.lineId, [&] (orbita::copiloto::Line& l)
        {
            l.undone = true;
            l.details.removeString (measuring);
            l.details.add (u ("\xe2\x9a\xa0 Deshecho autom\xc3\xa1ticamente: ") + why + u (". As\xc3\xad distorsionaba."));
        });
        copiloto->post (orbita::copiloto::Line::error,
                        u ("Deshice el \xc3\xbaltimo cambio solo: ") + why + u (". Los par\xc3\xa1metros volvieron a como estaban."));
        copiloto->addNote (u ("(APOGEO deshizo autom\xc3\xa1ticamente tu \xc3\xbaltimo cambio porque ") + why
                           + u (". Medici\xc3\xb3n con el cambio: ") + summary + u (". Propon\xc3\xa9 algo m\xc3\xa1s suave.)"));
        return;
    }

    const bool risk = watch.maxLim > kLimiterSoftDb || watch.maxClip > kClipSoftDb;
    copiloto->updateLine (watch.lineId, [&] (orbita::copiloto::Line& l)
    {
        l.details.removeString (measuring);
        l.details.add (u ("Despu\xc3\xa9s del cambio: ") + summary);
        if (risk)
            l.details.add (u ("\xe2\x9a\xa0 Riesgo de distorsi\xc3\xb3n (") + peaks + u ("): conviene no subir m\xc3\xa1s el volumen."));
    });
    copiloto->addNote (u ("(Medici\xc3\xb3n despu\xc3\xa9s de tu \xc3\xbaltimo cambio: ") + summary + " (" + peaks + ")"
                       + (risk ? u (". Hay riesgo de distorsi\xc3\xb3n: no subas m\xc3\xa1s el volumen.)") : juce::String (".)")));
}

juce::String ApogeoProcessor::copilotoContext() const
{
    juce::String s;
    const int style = getStyle();
    const int target = juce::jlimit (0, (int) apogeo::kTargets.size() - 1, (int) std::lround (targetParam->load()));
    s << "Estilo: " << juce::String::fromUTF8 (orbita::kStyles[(size_t) style].name)
      << " | objetivo: " << juce::String::fromUTF8 (apogeo::kTargets[(size_t) target].name) << " (" << juce::String (getTargetLufs(), 1) << " LUFS)"
      << " | techo: " << juce::String (getCeilingDb(), 1) << " dBTP\n";

    const float il = loudness.integrated.load(), tp = truePeak.truePeakDb();
    s << "Salida: integrado " << db1 (il) << " LUFS, corto plazo " << db1 (loudness.shortTerm.load())
      << " LUFS, LRA " << juce::String (loudness.lra.load(), 1) << " LU, true peak " << db1 (tp) << " dBTP";
    if (il > -70.0f && tp > -70.0f) s << ", PLR " << juce::String (tp - il, 1) << " dB";
    s << "\nEntrada: integrado " << db1 (inLoudness.integrated.load()) << " LUFS, true peak " << db1 (inTruePeak.truePeakDb()) << " dBTP\n";
    {
        const float inPk = inTruePeak.truePeakDb();
        if (inPk > -70.0f)
            s << juce::String::fromUTF8 ("Gain staging: picos despu\xc3\xa9s de la ganancia de entrada ") << juce::String (inPk + inGain->load(), 1)
              << " dBTP (objetivo -6)\n";
    }
    static const char* autoStates[] { "apagado", "midiendo", "ajustando el empuje", "en el objetivo",
                                      "frenado: no llega al objetivo sin distorsionar" };
    s << juce::String::fromUTF8 ("Reducci\xc3\xb3n reciente: limitador ") << juce::String (grRecentDb.load(), 1)
      << juce::String::fromUTF8 (" dB (l\xc3\xadmite 3), clipper ") << juce::String (clipRecentDb.load(), 1)
      << juce::String::fromUTF8 (" dB (l\xc3\xadmite 1,5)") << (distortionRisk() ? juce::String::fromUTF8 (" -> RIESGO DE DISTORSI\xc3\x93N") : juce::String())
      << juce::String::fromUTF8 (" | loudness autom\xc3\xa1tico: ") << autoStates[juce::jlimit (0, 4, loudAutoState.load())]
      << " | latencia " << juce::String (juce::roundToInt (1000.0 * latencySamples.load() / juce::jmax (1.0, currentSampleRate.load()))) << " ms";
    if (hostBpm.load() > 0.0) s << " | BPM " << juce::String (hostBpm.load(), 1);
    s << "\n";

    s << juce::String::fromUTF8 ("An\xc3\xa1lisis del tema: ");
    if (! analysis.valid)
        s << (analysisState == AnalysisState::listening ? juce::String ("escuchando...") : juce::String::fromUTF8 ("todav\xc3\xad" "a no se analiz\xc3\xb3 (bot\xc3\xb3n ANALIZAR Y MASTERIZAR)"));
    else
    {
        s << "listo (" << juce::String (juce::roundToInt (analysisSeconds)) << " s escuchados), " << analysis.drops << " drops, " << analysis.breaks
          << " breaks, side/mid " << juce::String (analysis.sideRatio, 2) << "\n";
        static const int bands[] { 3, 6, 9, 12, 15, 18, 21, 24, 27 };
        double mean = 0.0;
        for (int b : bands) mean += analysis.loudSpectrum[(size_t) b] - orbita::styleCurveDb (orbita::kStyles[(size_t) style], orbita::thirdCentre (b));
        mean /= (double) std::size (bands);
        s << juce::String::fromUTF8 ("Curva tonal contra el estilo (dB; + sobra, - falta): ");
        for (int b : bands)
        {
            const double d = analysis.loudSpectrum[(size_t) b] - orbita::styleCurveDb (orbita::kStyles[(size_t) style], orbita::thirdCentre (b)) - mean;
            s << juce::String (juce::roundToInt (orbita::thirdCentre (b))) << " Hz " << (d >= 0 ? "+" : "") << juce::String (d, 1) << "; ";
        }
    }
    s << "\n";
    if (! problems.isEmpty()) s << "Problemas detectados: " << problems.joinIntoString (" | ") << "\n";

    if (auto* r = getReference())
    {
        s << "Referencia cargada: " << r->name << " (" << juce::String (r->lufs, 1) << " LUFS, LRA " << juce::String (r->lra, 1)
          << " LU, true peak " << juce::String (r->truePeak, 1) << " dBTP, side/mid " << juce::String (r->sideRatio, 2) << ")";
        if (analysis.valid)
        {
            s << juce::String::fromUTF8 ("\nTono del tema contra la referencia (dB; + el tema tiene m\xc3\xa1s): ");
            for (int b : { 3, 6, 9, 12, 15, 18, 21, 24, 27 })
            {
                const float d = analysis.loudSpectrum[(size_t) b] - r->spectrum[(size_t) b];
                s << juce::String (juce::roundToInt (orbita::thirdCentre (b))) << " Hz " << (d >= 0 ? "+" : "") << juce::String (d, 1) << "; ";
            }
        }
        s << "\n";
    }
    if (isMonitoring()) s << juce::String::fromUTF8 ("Monitoreo activo (no exportar as\xc3\xad): ") <<monitoringDescription() << "\n";
    return s;
}
