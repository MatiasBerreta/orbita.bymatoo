#include "PluginProcessor.h"
#include "PluginEditor.h"

using namespace satelite;

namespace
{
constexpr float kFaderMin = -48.0f, kFaderMax = 12.0f;
constexpr float kAnalyzeSeconds = 8.0f;     // segundos con señal que necesita cada instancia
constexpr double kAnalyzeTimeoutMs = 45000.0;

float faderToGain (float db) { return db <= kFaderMin + 0.05f ? 0.0f : juce::Decibels::decibelsToGain (db); }
double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }
juce::String u8 (const char* s) { return juce::String::fromUTF8 (s); }

// Banda de espectro más cercana a cada octava (63 Hz .. 16 kHz)
const std::array<int, 9>& octaveBands()
{
    static const std::array<int, 9> b = []
    {
        static const float octaves[] { 63.0f, 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f };
        std::array<int, 9> r {};
        for (int o = 0; o < 9; ++o)
        {
            int best = 0;
            for (int k = 1; k < kBands; ++k)
                if (std::abs (std::log2 (bandCentreHz (k) / octaves[o])) < std::abs (std::log2 (bandCentreHz (best) / octaves[o]))) best = k;
            r[(size_t) o] = best;
        }
        return r;
    }();
    return b;
}

juce::uint32 randomUid() { return (juce::uint32) juce::Random::getSystemRandom().nextInt (0xfffffe) + 1u; }
} // namespace

SateliteProcessor::SateliteProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                          .withInput ("Sidechain", juce::AudioChannelSet::stereo(), false)),
      apvts (*this, nullptr, "SATELITE", createLayout())
{
    trim.attach (apvts, "trim");
    trimAuto.attach (apvts, "trim_auto");
    pol.attach (apvts, "pol");
    fader.attach (apvts, "fader");
    mute.attach (apvts, "mute");
    strength.attach (apvts, "bal_strength");
    clean.attach (apvts);
    eq.attach (apvts);
    dyn.attach (apvts);
    color.attach (apvts);
    stereo.attach (apvts);
    space.attach (apvts);
    mix.attach (apvts);
    refOn.attach (apvts, "ref_on");
    low.attach (apvts);

    apvts.state.setProperty ("name", "SATELITE", nullptr);
    slotIndex = network->claim();
    seenAnalyzeSerial = network->analyzeSerial.load();
    seenPeakReq = network->peakRequestSerialNow();
    seenPeakReport = network->peakReportSerialNow();
    // ID estable: se guarda en el proyecto; una pista duplicada recibe uno nuevo (ver adoptUid)
    do uid = randomUid();
    while (slotIndex >= 0 && network->uidInUse (uid, slotIndex));
    apvts.state.setProperty ("uid", (juce::int64) uid, nullptr);
    if (slotIndex >= 0)
    {
        network->slot (slotIndex).name = getInstanceName();
        network->slot (slotIndex).uid = uid;
    }
    startTimerHz (15);
}

SateliteProcessor::~SateliteProcessor()
{
    stopTimer();
    copiloto.reset();   // corta el pedido en curso a la API (si hay)
    if (slotIndex >= 0)
    {
        int me = slotIndex;
        network->analyzeCoordinator.compare_exchange_strong (me, -1);
        network->release (slotIndex);
    }
}

juce::AudioProcessorValueTreeState::ParameterLayout SateliteProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    auto db = [] (float v, int) { return String (v, 1) + " dB"; };

    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "trim", 1 }, "Trim de entrada",
                                                  NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f,
                                                  AudioParameterFloatAttributes().withLabel ("dB").withStringFromValueFunction (db)));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "trim_auto", 1 }, "Gain staging automatico", false));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "pol", 1 }, "Polaridad invertida", false));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "fader", 1 }, "Fader",
                                                  NormalisableRange<float> (kFaderMin, kFaderMax, 0.1f, 1.3f), 0.0f,
                                                  AudioParameterFloatAttributes().withLabel ("dB").withStringFromValueFunction (
                                                      [] (float v, int) { return v <= kFaderMin + 0.05f ? String ("-inf dB") : String (v, 1) + " dB"; })));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "mute", 1 }, "Mute", false));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "bal_strength", 1 }, "Fuerza del balance",
                                                  NormalisableRange<float> (0.0f, 100.0f, 1.0f), 70.0f,
                                                  AudioParameterFloatAttributes().withLabel ("%").withStringFromValueFunction (
                                                      [] (float v, int) { return String (juce::roundToInt (v)) + " %"; })));
    CleanModule::addParams (l);
    EqModule::addParams (l);
    DynModule::addParams (l);
    ColorModule::addParams (l);
    StereoModule::addParams (l);
    SpaceModule::addParams (l);
    MixModule::addParams (l);
    LowModule::addParams (l);
    return l;
}

bool SateliteProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    if (in != out) return false;
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    if (layouts.inputBuses.size() > 1)
    {
        const auto sc = layouts.getChannelSet (true, 1);
        if (! sc.isDisabled() && sc != juce::AudioChannelSet::mono() && sc != juce::AudioChannelSet::stereo())
            return false;
    }
    return true;
}

void SateliteProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    sr = sampleRate;
    inLoudness.prepare (sr);
    dropLoudness.prepare (sr);
    outLoudness.prepare (sr);
    analyzer.prepare (sr);
    clean.prepare (sr, samplesPerBlock);
    eq.prepare (sr, samplesPerBlock);
    dyn.prepare (sr, samplesPerBlock);
    color.prepare (sr, samplesPerBlock);
    stereo.prepare (sr, samplesPerBlock);
    space.prepare (sr, samplesPerBlock);
    mix.prepare (sr, samplesPerBlock);
    refAnalyzer.prepare (sr);
    low.prepare (sr, samplesPerBlock);
    inGain.reset (sr, 0.02);
    outGain.reset (sr, 0.02);
    inGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (trim()) * (pol.on() ? -1.0f : 1.0f));
    outGain.setCurrentAndTargetValue (faderToGain (fader()) * (mute.on() ? 0.0f : 1.0f));
    holdTimerMs[0] = holdTimerMs[1] = 0.0;
    setLatencySamples (0);
}

static void applyRamp (juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear>& g, float* const* x, int numCh, int n)
{
    if (g.isSmoothing())
    {
        for (int i = 0; i < n; ++i)
        {
            const float v = g.getNextValue();
            for (int ch = 0; ch < numCh; ++ch) x[ch][i] *= v;
        }
    }
    else if (g.getTargetValue() != 1.0f)
    {
        for (int ch = 0; ch < numCh; ++ch) juce::FloatVectorOperations::multiply (x[ch], g.getTargetValue(), n);
    }
}

void SateliteProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    auto main = getBusBuffer (buffer, true, 0);
    const int numCh = juce::jmin (2, main.getNumChannels());
    const int n = main.getNumSamples();
    for (int ch = main.getNumChannels(); ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, n);
    if (numCh == 0 || n == 0)
        return;
    float* const* x = main.getArrayOfWritePointers();

    HostInfo host;
    if (useTestHost) host = testHost;
    else if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            host.playing = pos->getIsPlaying();
            if (auto bpm = pos->getBpm()) host.bpm = *bpm;
            if (auto ppq = pos->getPpqPosition()) host.ppq = *ppq;
            if (auto ts = pos->getTimeInSamples()) host.timeSamples = *ts;
        }
    hostBpm.store (host.bpm);
    hostPlaying.store (host.playing);
    hostPpq.store (host.ppq);
    if (useTestHost)   // avanza el transporte simulado
    {
        testHost.ppq += n * testHost.bpm / (60.0 * sr);
        testHost.timeSamples += n;
    }

    // ---- MAIN (en el master de Ableton): solo mide el pico por posición del tema; el sonido pasa intacto
    if (isMain.load())
    {
        float pk = 0.0f;
        for (int ch = 0; ch < numCh; ++ch) pk = juce::jmax (pk, main.getMagnitude (ch, 0, n));
        const long long segLen = juce::jmax ((long long) 1, (long long) (sr * MasterPeaks::kSegSeconds));
        if (host.playing && host.timeSamples >= 0)
        {
            const long long seg = host.timeSamples / segLen;
            if (seg != curSeg) { if (curSeg >= 0) pushPeakItem (curSeg, satk::gainToDb (curSegPk)); curSeg = seg; curSegPk = 0.0f; }
            curSegPk = juce::jmax (curSegPk, pk);
        }
        else if (curSeg >= 0) { pushPeakItem (curSeg, satk::gainToDb (curSegPk)); curSeg = -1; }
        mainSamples += n;
        mainSamplesNow.store (mainSamples);
        for (int ch = 0; ch < 2; ++ch)
        {
            const float d = satk::gainToDb (main.getMagnitude (juce::jmin (ch, numCh - 1), 0, n));
            outMeterDb[(size_t) ch].store (juce::jmax (d, outMeterDb[(size_t) ch].load() - (float) (20.0 * n / sr), -100.0f));
        }
        if (slotIndex >= 0)
        {
            network->slot (slotIndex).lastAudioMs.store (nowMs());
            network->slot (slotIndex).samplesDone.fetch_add (n);
        }
        return;
    }
    if (curSeg >= 0) curSeg = -1;

    if (resetRequested.exchange (false))
    {
        inLoudness.resetAll();
        dropLoudness.resetAll();
        inPeakMax.store (0.0f);
        activeSeconds.store (0.0f);
        dropSeconds.store (0.0f);
        activeHold = 0.0;
    }

    // ---- medición de entrada (antes del trim). Con kick en el proyecto se mide aparte el drop:
    // el análisis nunca compara el break de un canal con el drop de otro.
    inLoudness.process (main.getArrayOfReadPointers(), numCh, n);
    const bool inDrop = mix.section.load() == MixModule::kSecDrop;
    if (inDrop) dropLoudness.process (main.getArrayOfReadPointers(), numCh, n);
    float pk = inPeakMax.load();
    double sumSq = 0.0;
    for (int ch = 0; ch < numCh; ++ch)
    {
        pk = juce::jmax (pk, main.getMagnitude (ch, 0, n));
        const float rms = main.getRMSLevel (ch, 0, n);
        sumSq += (double) rms * rms;
    }
    inPeakMax.store (pk);
    // tiempo con señal (con 0,5 s de retención: un hat entre golpes cuenta como activo)
    if (sumSq / numCh > 1.0e-6)   // -60 dBFS RMS
        activeHold = 0.5;
    if (activeHold > 0.0)
    {
        activeHold -= n / sr;
        activeSeconds.store (activeSeconds.load() + (float) (n / sr));
        if (inDrop) dropSeconds.store (dropSeconds.load() + (float) (n / sr));
    }

    mix.storeDry (main.getArrayOfReadPointers(), numCh, n);   // original para el A/B

    // ---- 1 ENTRADA: trim + polaridad (rampa que pasa por cero sin clicks)
    inGain.setTargetValue (juce::Decibels::decibelsToGain (trim()) * (pol.on() ? -1.0f : 1.0f));
    applyRamp (inGain, x, numCh, n);
    analyzer.push (main.getArrayOfReadPointers(), numCh, n);

    // ---- 2 LIMPIEZA
    clean.process (x, numCh, n);

    // ---- 3 EQ (M/S, dinámica, anti-choque, resonancias)
    eq.process (x, numCh, n);

    // ---- 4 DINÁMICA (transientes, compresor/paralela, multibanda, clipper)
    color.processDeEss (x, numCh, n);   // de-esser antes de comprimir
    dyn.process (x, numCh, n);

    // ---- 6 COLOR: saturación (cinta / válvula / transistor)
    color.processSat (x, numCh, n);

    // ---- 7 ESTÉREO: paneo y ancho (antes de graves: el mono de graves corrige lo que abra el ancho)
    stereo.process (x, numCh, n);

    // ---- 5 GRAVES (fase, groove del kick, ducking, mono)
    {
        const float* const* sc = nullptr;
        int scCh = 0;
        if (getBusCount (true) > 1 && getBus (true, 1)->isEnabled())
        {
            auto scBuf = getBusBuffer (buffer, true, 1);
            if (scBuf.getNumChannels() > 0) { sc = scBuf.getArrayOfReadPointers(); scCh = juce::jmin (2, scBuf.getNumChannels()); }
        }
        low.process (x, numCh, n, sc, scCh, host, slotIndex >= 0 ? &network.getObject() : nullptr, slotIndex, cachedType.load());
    }

    // ---- 9a RIDER de volumen (antes del espacio: la reverb no sube y baja con el rider)
    mix.processRider (x, numCh, n);

    // ---- 8 ESPACIO: reverb y delay internos (retorno sumado antes del fader, como un envío post-fader)
    space.process (x, numCh, n, host.bpm);

    // ---- 9b SALIDA: headroom, volumen por sección y A/B con loudness igualado
    mix.processOut (x, numCh, n);

    // referencia por sidechain (solo se mide)
    if (refOn.on() && getBusCount (true) > 1 && getBus (true, 1)->isEnabled())
    {
        auto scBuf = getBusBuffer (buffer, true, 1);
        if (scBuf.getNumChannels() > 0) refAnalyzer.push (scBuf.getArrayOfReadPointers(), juce::jmin (2, scBuf.getNumChannels()), n);
    }

    // ---- FADER + mute
    outGain.setTargetValue (faderToGain (fader()) * (mute.on() ? 0.0f : 1.0f));
    applyRamp (outGain, x, numCh, n);

    // ---- medición de salida
    outLoudness.process (main.getArrayOfReadPointers(), numCh, n);
    const double blockMs = 1000.0 * n / sr;
    for (int ch = 0; ch < 2; ++ch)
    {
        const float mag = main.getMagnitude (juce::jmin (ch, numCh - 1), 0, n);
        const float d = satk::gainToDb (mag);
        const float decayed = outMeterDb[(size_t) ch].load() - (float) (20.0 * n / sr);
        outMeterDb[(size_t) ch].store (juce::jmax (d, decayed, -100.0f));
        holdTimerMs[ch] += blockMs;
        if (d >= outPeakHoldDb[(size_t) ch].load() || holdTimerMs[ch] > 1500.0)
        {
            outPeakHoldDb[(size_t) ch].store (d);
            holdTimerMs[ch] = 0.0;
        }
        if (mag > 1.0f) outClip.store (1.0f);
    }

    if (slotIndex >= 0)
    {
        network->slot (slotIndex).lastAudioMs.store (nowMs());
        network->slot (slotIndex).samplesDone.fetch_add (n);
    }
}

//==============================================================================
juce::String SateliteProcessor::getInstanceName() const { return apvts.state.getProperty ("name", "SATELITE").toString(); }

void SateliteProcessor::setInstanceName (const juce::String& n, bool userEdited)
{
    const auto cleanName = n.trim().substring (0, 40);
    if (cleanName.isEmpty()) return;
    // Ableton manda el nombre de la pista cada vez que carga el proyecto: si no cambió, no se toca nada
    if (cleanName == getInstanceName() && ! userEdited) return;
    apvts.state.setProperty ("name", cleanName, nullptr);
    if (userEdited) apvts.state.setProperty ("nameSet", true, nullptr);
    // se adivina solo lo que el productor no eligió a mano
    if (! (bool) apvts.state.getProperty ("typeSet", false))
    {
        const int t = guessType (cleanName, getType());
        apvts.state.setProperty ("type", t, nullptr);
        if (t == kMixBus && ! (bool) apvts.state.getProperty ("levelSet", false)) apvts.state.setProperty ("level", (int) kBus, nullptr);
        if (! (bool) apvts.state.getProperty ("groupSet", false)) apvts.state.setProperty ("group", defaultGroupFor (t), nullptr);
    }
}

void SateliteProcessor::updateTrackProperties (const TrackProperties& p)
{
    const juce::SpinLock::ScopedLockType lk (trackLock);
    if (p.name.isNotEmpty()) pendingTrackName = p.name;
    if (! p.colour.isTransparent()) pendingTrackColour = p.colour.getARGB();
    trackDirty = true;
}

bool SateliteProcessor::setParam (const juce::String& id, float value, int origin)
{
    auto* p = apvts.getParameter (id);
    if (p == nullptr) return false;
    // lo que dejó la IA no lo pisa ningún proceso automático
    if (origin == kOrigAuto && isLocked (id)) { ++blockedAutoChanges; return false; }
    const float before = p->convertFrom0to1 (p->getValue());
    const float v = p->convertTo0to1 (value);
    if (std::fabs (p->getValue() - v) < 1.0e-6f)
    {
        if (origin == kOrigAi) { aiLocks[id] = before; saveLocks(); }   // la IA lo dejó como estaba: igual queda bloqueado
        return true;
    }
    p->beginChangeGesture();
    p->setValueNotifyingHost (v);
    p->endChangeGesture();
    seenNorm[id] = p->getValue();   // cambio propio: trackOrigins no lo confunde con uno del productor
    onParamChanged (id, before, p->convertFrom0to1 (p->getValue()), origin);
    return true;
}

void SateliteProcessor::setParamOf (int s, const juce::String& id, float value, int origin)
{
    if (s == slotIndex) setParam (id, value, origin);
    else if (s >= 0) network->send (s, id, value, origin);
}

int SateliteProcessor::applyChanges (const Changes& changes, int origin)
{
    int n = 0;
    for (auto& c : changes) if (setParam (c.first, c.second, origin)) ++n;
    return n;
}

//==============================================================================
// Origen de los cambios
//==============================================================================
// Cambios que no pasaron por setParam: la perilla de la interfaz, la automatización de Ableton o la carga
// del proyecto. Durante la carga son del host; si no, del productor.
void SateliteProcessor::trackOrigins()
{
    const bool loaded = stateJustLoaded.exchange (false);
    if (loaded)
    {
        loadLocks();
        adoptUid();
        const bool ta = getParam ("trim_auto") > 0.5f;
        trimAutoState = ! ta ? 0 : ((bool) apvts.state.getProperty ("trimAutoDone", false) ? 2 : 1);
        if (master.deserialize (apvts.state.getProperty ("masterSegs", "").toString()))   // el pico del tema vuelve con el proyecto
            seenMixSerial = network->mixSerial.load();
    }
    for (auto* p : getParameters())
    {
        auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p);
        if (rp == nullptr) continue;
        const auto id = rp->getParameterID();
        const float norm = rp->getValue();
        auto it = seenNorm.find (id);
        if (it == seenNorm.end()) { seenNorm[id] = norm; continue; }
        if (std::fabs (it->second - norm) < 1.0e-6f) continue;
        const float before = rp->convertFrom0to1 (it->second), after = rp->convertFrom0to1 (norm);
        it->second = norm;
        onParamChanged (id, before, after, (loaded || ! originsSeeded) ? kOrigHost : kOrigUser);
    }
    originsSeeded = true;
}

void SateliteProcessor::onParamChanged (const juce::String& id, float before, float after, int origin)
{
    originLog.push_back ({ id, before, after, origin });
    if (originLog.size() > 400) originLog.erase (originLog.begin(), originLog.begin() + 100);

    if (origin == kOrigAi) { aiLocks[id] = after; saveLocks(); }
    else if ((origin == kOrigUser || origin == kOrigUndo) && aiLocks.erase (id) > 0) saveLocks();   // lo cambiaste vos: se libera
    else if (origin == kOrigPeak && isLocked (id)) { aiLocks[id] = after; saveLocks(); }   // el ajuste de picos corre todo junto: sigue bloqueado

    // la mezcla cambió: lo medido del master queda viejo. Solo cambios puntuales (vos, la IA, deshacer); los procesos
    // automáticos avisan una vez al terminar (Analizar, gain staging), no en cada ajuste fino que hacen solos.
    if ((origin == kOrigUser || origin == kOrigAi || origin == kOrigUndo) && slotIndex >= 0) network->mixSerial.fetch_add (1);

    // gain staging automático: solo cuando lo prendés vos (ni la carga del proyecto, ni la IA, ni deshacer)
    if (id == "trim_auto")
    {
        if (after > 0.5f && origin == kOrigUser)
        {
            resetMeasurement();
            trimAutoState = 1;
            apvts.state.setProperty ("trimAutoDone", false, nullptr);
        }
        else if (after < 0.5f) trimAutoState = 0;
    }
}

int SateliteProcessor::countOrigin (int origin) const
{
    int n = 0;
    for (auto& e : originLog) if (e.origin == origin) ++n;
    return n;
}

juce::StringArray SateliteProcessor::lockedParams() const
{
    juce::StringArray a;
    for (auto& l : aiLocks) a.add (l.first);
    return a;
}

void SateliteProcessor::clearLocks()
{
    if (aiLocks.empty()) return;
    aiLocks.clear();
    saveLocks();
}

void SateliteProcessor::saveLocks()
{
    juce::String s;
    for (auto& l : aiLocks) s << l.first << "=" << juce::String (l.second, 4) << ";";
    apvts.state.setProperty ("aiLocks", s, nullptr);
}

void SateliteProcessor::loadLocks()
{
    aiLocks.clear();
    juce::StringArray parts;
    parts.addTokens (apvts.state.getProperty ("aiLocks", "").toString(), ";", "");
    for (auto& p : parts)
        if (p.contains ("=") && apvts.getParameter (p.upToFirstOccurrenceOf ("=", false, false)) != nullptr)
            aiLocks[p.upToFirstOccurrenceOf ("=", false, false)] = p.fromFirstOccurrenceOf ("=", false, false).getFloatValue();
}

// Al cargar: se usa el ID guardado, salvo que otra instancia abierta ya lo tenga (pista duplicada)
void SateliteProcessor::adoptUid()
{
    const auto saved = (juce::uint32) (juce::int64) apvts.state.getProperty ("uid", (juce::int64) 0);
    if (saved != 0) uid = saved;
    while (slotIndex >= 0 && network->uidInUse (uid, slotIndex)) uid = randomUid();
    apvts.state.setProperty ("uid", (juce::int64) uid, nullptr);   // proyectos viejos (sin ID) quedan con el actual
    if (slotIndex >= 0) network->slot (slotIndex).uid = uid;
}

//==============================================================================
void SateliteProcessor::resetMeasurement()
{
    trimAtMeasure = trim();
    activeSeconds.store (0.0f);
    dropSeconds.store (0.0f);
    inPeakMax.store (0.0f);
    resetRequested.store (true);
    analyzer.reset();
    clean.gate.resetHistogram();
    low.resetLearning();
    stereo.resetLearning();
    mix.resetMeasurement();
}

void SateliteProcessor::applyCommands()
{
    if (slotIndex < 0) return;
    auto cmds = network->takeCommands (slotIndex);
    // trim y fader van juntos (el gain staging compensa uno con el otro): si la IA bloqueó uno, no se mueve ninguno
    bool levelBlocked = false;
    for (auto& c : cmds)
        if (c.origin == kOrigAuto && (c.id == "trim" || c.id == "fader") && isLocked (c.id)) levelBlocked = true;
    for (auto& c : cmds)
    {
        if (apvts.getParameter (c.id) == nullptr) continue;
        if (levelBlocked && c.origin == kOrigAuto && (c.id == "trim" || c.id == "fader")) { ++blockedAutoChanges; continue; }
        setParam (c.id, c.value, c.origin);
    }
}

void SateliteProcessor::publish()
{
    if (slotIndex < 0) return;
    auto& s = network->slot (slotIndex);
    s.name = getInstanceName();
    s.level = getLevel();
    s.type = getType();
    s.group = getGroup();
    s.colour = getTrackColour().getARGB();
    s.uid = uid;
    s.activeLufs = measuredLufs();
    s.measuredSection = measuredSection();
    s.section = mix.section.load();
    s.shortTermOut = outLoudness.shortTerm.load();
    {
        const float o = outLoudness.shortTerm.load(), i = inLoudness.shortTerm.load();
        s.gainDb = (o > -70.0f && i > -70.0f) ? o - i : -100.0f;
    }
    s.outPeakDb = juce::jmax (outPeakHoldDb[0].load(), outPeakHoldDb[1].load());
    s.peakInDb = satk::gainToDb (inPeakMax.load());
    s.meterDb = juce::jmax (outMeterDb[0].load(), outMeterDb[1].load());
    s.activeSeconds = activeSeconds.load();
    s.faderDb = fader();
    s.trimDb = trim();
    s.muted = mute.on();
    s.secDropDb = getParam ("sec_drop");
    s.secBreakDb = getParam ("sec_break");
    s.secOn = getParam ("sec_on") > 0.5f;

    // espectro de salida estimado: entrada (después del trim) + respuesta de la cadena + fader
    if (analyzer.numFrames() > 0)
    {
        const bool full = ++publishCounter % 4 == 0;
        if (full) analyzer.fillBands (s.spectrum, true);
        analyzer.fillBands (s.liveSpectrum, false);
        const float fd = mute.on() ? -100.0f : fader();
        for (int k = 0; k < kBands; ++k)
        {
            const float m = (float) (20.0 * std::log10 (juce::jmax (1.0e-6, chainMagnitude (bandCentreHz (k))))) + fd;
            if (full) s.spectrum[(size_t) k].store (s.spectrum[(size_t) k].load() + m);
            s.liveSpectrum[(size_t) k].store (s.liveSpectrum[(size_t) k].load() + m);
        }
    }
}

AutoContext SateliteProcessor::makeAutoContext() const
{
    AutoContext c;
    c.type = getType(); c.level = getLevel(); c.group = getGroup();
    c.sampleRate = sr;
    c.analyzer = &analyzer;
    c.activeLufs = measuredLufs();
    c.peakDb = satk::gainToDb (inPeakMax.load());
    c.trimDb = trim();
    c.levelOffset = trim() - trimAtMeasure;
    c.noiseP10 = clean.gate.percentileDb (0.10) + c.levelOffset;
    c.levelP90 = clean.gate.percentileDb (0.90) + c.levelOffset;
    c.state = const_cast<juce::AudioProcessorValueTreeState*> (&apvts);
    c.bpm = hostBpm.load();
    return c;
}

int SateliteProcessor::runAuto (int modules, const juce::String& label, juce::uint32 group)
{
    if (getType() == kMain) return 0;   // el Main no procesa
    const auto ctx = makeAutoContext();
    Changes all;
    if (modules & kAutoClean)
        for (auto& c : CleanModule::autoSettings (ctx)) all.push_back (c);
    if (modules & kAutoEq)
        for (auto& c : EqModule::autoSettings (ctx)) all.push_back (c);
    if (modules & kAutoDyn)
        for (auto& c : DynModule::autoSettings (ctx)) all.push_back (c);
    if (modules & kAutoColor)
        for (auto& c : ColorModule::autoSettings (ctx)) all.push_back (c);
    if (modules & kAutoStereo)
        for (auto& c : StereoModule::autoSettings (ctx, stereo, slotIndex >= 0 ? &network.getObject() : nullptr, slotIndex)) all.push_back (c);
    if (modules & kAutoSpace)
        for (auto& c : SpaceModule::autoSettings (ctx)) all.push_back (c);
    if (modules & kAutoMix)
        for (auto& c : MixModule::autoSettings (ctx, mix)) all.push_back (c);
    if ((modules & kAutoRef) && refOn.on())
        for (auto& c : referenceMatch()) all.push_back (c);
    if (modules & kAutoLow)
        for (auto& c : LowModule::autoSettings (ctx, low, slotIndex >= 0 ? &network.getObject() : nullptr, slotIndex)) all.push_back (c);

    // lo que dejó la IA no se toca (hasta que lo cambies a mano o vuelvas a Analizar)
    int blocked = 0;
    Changes allowed;
    for (auto& c : all)
        if (isLocked (c.first)) ++blocked;
        else allowed.push_back (c);
    blockedAutoChanges += blocked;
    lastMessage = label;
    if (blocked > 0) lastMessage << " (" << blocked << u8 (" par\xc3\xa1metros quedaron como los dej\xc3\xb3 la IA)");
    if (allowed.empty()) return 0;
    Snapshot snap { label, group, {} };
    Snapshot::Entry e { slotIndex, slotIndex >= 0 ? network->slot (slotIndex).serial.load() : 0u, {} };
    for (auto& c : allowed) e.values.push_back ({ c.first, getParam (c.first) });
    snap.entries.push_back (std::move (e));
    if (slotIndex >= 0) network->pushSnapshot (std::move (snap));
    const int n = applyChanges (allowed, kOrigAuto);
    if (n > 0 && slotIndex >= 0) network->mixSerial.fetch_add (1);   // cambio puntual de la mezcla
    return n;
}

void SateliteProcessor::tick()
{
    trackOrigins();   // primero: quién cambió qué desde el último tick
    isMain = getType() == kMain;

    // nombre y color de la pista de Ableton
    {
        juce::String name;
        juce::uint32 colour = 0;
        bool dirty = false;
        {
            const juce::SpinLock::ScopedLockType lk (trackLock);
            std::swap (dirty, trackDirty);
            name = pendingTrackName;
            colour = pendingTrackColour;
        }
        if (dirty)
        {
            if (colour != 0) apvts.state.setProperty ("colour", (juce::int64) colour, nullptr);
            if (name.isNotEmpty() && ! (bool) apvts.state.getProperty ("nameSet", false))
                setInstanceName (name, false);
        }
    }

    analyzer.update();
    if (refOn.on()) refAnalyzer.update();
    applyCommands();
    publishParams();   // para el asistente y la verificación

    // secciones: con kick sonando = drop, sin kick = intro/break (con 1 s de confirmación)
    {
        int cand = MixModule::kSecNone;
        const double now = juce::Time::getMillisecondCounterHiRes();
        for (int j : network->usedSlots())
        {
            auto& sl = network->slot (j);
            const int ty = sl.type.load();
            if ((ty == kKick || ty == kDrumsKick) && now - sl.lastAudioMs.load() < 3000.0)
            {
                const int c = sl.meterDb.load() > -50.0f ? MixModule::kSecDrop : MixModule::kSecBreak;
                if (cand != MixModule::kSecDrop) cand = c;   // con varios kicks, alcanza con que uno suene
            }
        }
        if (cand != sectionCandidate) { sectionCandidate = cand; sectionTicks = 0; }
        else if (++sectionTicks >= 15 || cand == MixModule::kSecNone) mix.section.store (cand);
        space.sendOffsetDb.store (mix.spaceOffsetDb());
    }

    // A/B: mide cuánto más fuerte suena el proceso que el original (congelado mientras se escucha el original)
    if (! mix.abOn() && ! mute.on() && fader() > kFaderMin + 0.5f)
    {
        const float outSt = outLoudness.shortTerm.load(), inSt = inLoudness.shortTerm.load();
        if (outSt > -70.0f && inSt > -70.0f)
        {
            const float target = juce::jlimit (-24.0f, 24.0f, (outSt - fader()) - inSt);
            mix.abMatchDb.store (mix.abMatchDb.load() + 0.3f * (target - mix.abMatchDb.load()));
        }
    }
    eq.updateUnmask (*network, slotIndex, getType(), analyzer);
    eq.updateResonances (analyzer);
    cachedType.store (getType());
    low.tick (*network, slotIndex, getType(), analyzer, juce::Time::getMillisecondCounterHiRes());

    // análisis global pedido por alguna instancia
    const auto serial = network->analyzeSerial.load();
    if (serial != seenAnalyzeSerial)
    {
        seenAnalyzeSerial = serial;
        clearLocks();   // Analizar libera lo que había dejado la IA
        resetMeasurement();
        analyzeState = kMeasuring;
        analyzeProgress = 0.0f;
    }

    // gain staging automático de esta instancia sola: arranca solo cuando lo prendés vos (ver onParamChanged),
    // corrige una vez y queda fijado (también después de guardar y reabrir)
    if (! trimAuto.on()) trimAutoState = 0;
    if (trimAutoState == 1 && analyzeState != kMeasuring && activeSeconds.load() >= 6.0f)
    {
        if (isLocked ("trim") || isLocked ("fader"))
        {
            lastMessage = u8 ("Gain staging: el trim y el fader quedan como los dej\xc3\xb3 la IA");
            ++blockedAutoChanges;
        }
        else
        {
            const float t0 = trim(), f0 = fader();
            const float t1 = gainStagingTrim (measuredLufs(), satk::gainToDb (inPeakMax.load()));
            if (slotIndex >= 0)
                network->pushSnapshot ({ "Gain staging: " + getInstanceName(), 0,
                                         { { slotIndex, network->slot (slotIndex).serial.load(), { { "trim", t0 }, { "fader", f0 } } } } });
            setParam ("trim", t1, kOrigAuto);
            setParam ("fader", juce::jlimit (kFaderMin, kFaderMax, f0 - (t1 - t0)), kOrigAuto);   // el nivel de salida no cambia
            lastMessage = "Gain staging listo: trim " + juce::String (t1, 1) + " dB";
            if (slotIndex >= 0) network->mixSerial.fetch_add (1);
        }
        trimAutoState = 2;
        apvts.state.setProperty ("trimAutoDone", true, nullptr);
    }

    if (analyzeState == kMeasuring)
    {
        analyzeProgress = juce::jmin (1.0f, activeSeconds.load() / kAnalyzeSeconds);
        if (network->analyzeCoordinator.load() == slotIndex && slotIndex >= 0)
        {
            coordinateAnalyze();
        }
        else if (network->analyzeDoneSerial.load() == seenAnalyzeSerial
                 || nowMs() - network->analyzeStartMs.load() > kAnalyzeTimeoutMs + 5000.0)
        {
            analyzeState = kDone;
            runAuto (kAutoAll, "Analizar: " + getInstanceName(), seenAnalyzeSerial);
            lastMessage = "Analisis listo";
        }
    }

    isMain = getType() == kMain;   // también al final: el tipo puede cambiar en este mismo tick (nombre de la pista)
    publish();
    agentStep();
    masterTick();

    // resultado de un ajuste de picos que pidió esta instancia
    if (slotIndex >= 0)
        for (auto& rep : network->takePeakReports (seenPeakReport, uid))
        {
            lastPeakReport = rep;
            peakReportLog.add (rep);
            lastMessage = rep.upToFirstOccurrenceOf ("\n", false, false);
            if (copiloto != nullptr) copiloto->postInfo (rep);
        }
}

std::vector<BalanceEntry> SateliteProcessor::collectEntries()
{
    std::vector<BalanceEntry> v;
    for (int i : network->usedSlots())
    {
        auto& s = network->slot (i);
        if (s.type.load() == kMain) continue;   // el master no se balancea
        BalanceEntry e;
        e.id = i;
        e.level = s.level; e.type = s.type; e.group = s.group;
        e.activeLufs = s.activeSeconds.load() >= 2.0f ? s.activeLufs.load() : -100.0f;
        e.trimDb = s.trimDb; e.faderDb = s.faderDb;
        v.push_back (e);
    }
    return v;
}

void SateliteProcessor::coordinateAnalyze()
{
    const double elapsed = nowMs() - network->analyzeStartMs.load();
    bool ready = true;
    for (int i : network->usedSlots())
    {
        auto& s = network->slot (i);
        if (s.type.load() == kMain) continue;
        const bool playing = nowMs() - s.lastAudioMs.load() < 2000.0;
        if (playing && s.activeSeconds.load() < kAnalyzeSeconds) ready = false;
    }
    if (! ((ready && elapsed > 2000.0) || elapsed > kAnalyzeTimeoutMs))
        return;

    publish();
    auto entries = collectEntries();
    applyBalance (entries, "Analizar: gain staging + balance", true, seenAnalyzeSerial);
    network->analyzeCoordinator = -1;
    network->analyzeDoneSerial = seenAnalyzeSerial;
    analyzeState = kDone;
    runAuto (kAutoAll, "Analizar: " + getInstanceName(), seenAnalyzeSerial);
    lastMessage = "Analisis listo: gain staging, balance y limpieza en todas las instancias";
    network->mixSerial.fetch_add (1);
    if (network->mainSlot.load() >= 0) network->requestPeakAdjust ("Analizar", uid, seenAnalyzeSerial);
    else lastMessage << u8 (" (sin instancia Main en el master: los picos no se ajustan a -6)");
}

void SateliteProcessor::applyBalance (std::vector<BalanceEntry>& entries, const juce::String& label, bool withGainStaging, juce::uint32 group)
{
    Snapshot snap { label, group, {} };
    std::vector<float> newTrims;
    int changed = 0;
    for (auto& e : entries)
    {
        snap.entries.push_back ({ e.id, network->slot (e.id).serial.load(), { { "trim", e.trimDb }, { "fader", e.faderDb } } });
        float t = e.trimDb;
        if (withGainStaging && e.activeLufs > -70.0f)
        {
            t = gainStagingTrim (e.activeLufs, network->slot (e.id).peakInDb.load());
            e.faderDb -= (t - e.trimDb);   // el gain staging no cambia el nivel de salida
            e.trimDb = t;
        }
        newTrims.push_back (t);
    }

    BalanceSettings bs;
    bs.strength = strength() / 100.0f;
    computeBalance (entries, bs);

    for (size_t k = 0; k < entries.size(); ++k)
    {
        auto& e = entries[k];
        auto& s = network->slot (e.id);
        const float newFader = juce::jlimit (kFaderMin, kFaderMax, e.newFaderDb);
        if (withGainStaging && std::fabs (newTrims[k] - s.trimDb.load()) > 0.05f) network->send (e.id, "trim", newTrims[k], kOrigAuto);
        if (std::fabs (newFader - s.faderDb.load()) > 0.05f) { network->send (e.id, "fader", newFader, kOrigAuto); ++changed; }
    }
    network->pushSnapshot (std::move (snap));
    if (changed > 0) network->mixSerial.fetch_add (1);
    lastMessage = label + ": " + juce::String (changed) + " faders ajustados";
    applyCommands();
}

void SateliteProcessor::startAnalyze()
{
    if (slotIndex < 0)
    {
        runAuto (kAutoAll, "Auto: " + getInstanceName());
        return;
    }
    network->analyzeCoordinator = slotIndex;
    network->analyzeStartMs = nowMs();
    network->analyzeSerial.fetch_add (1);
    lastMessage = "Analizando: reproduci la parte mas completa del tema (el drop)";
}

void SateliteProcessor::balanceNow()
{
    if (slotIndex < 0) return;
    publish();
    auto entries = collectEntries();
    applyBalance (entries, "Balance automatico", false, 0);
}

//==============================================================================
void SateliteProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto st = apvts.copyState();
    if (isMain.load() && ! master.segs.empty()) st.setProperty ("masterSegs", master.serialize(), nullptr);
    if (auto xml = st.createXml())
        copyXmlToBinary (*xml, destData);
}

void SateliteProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
        {
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
            // los valores que cambian ahora son del proyecto (Ableton), no tuyos: no disparan nada
            stateJustLoaded = true;
        }
}

juce::AudioProcessorEditor* SateliteProcessor::createEditor() { return new SateliteEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SateliteProcessor(); }

//==============================================================================
bool SateliteProcessor::referenceDiff (std::array<float, kRefBands>& diff) const
{
    if (refAnalyzer.numFrames() < 20 || analyzer.numFrames() < 20) return false;
    std::array<double, kRefBands> r {}, m {};
    for (int b = 0; b < kRefBands; ++b)
    {
        const double lo = refBandLo (b), hi = lo * 2.0;
        r[(size_t) b] = refAnalyzer.bandDb (lo, hi, true);
        m[(size_t) b] = analyzer.bandDb (lo, hi, true) + 20.0 * std::log10 (juce::jmax (1.0e-6, chainMagnitude (std::sqrt (lo * hi))));
    }
    // solo el tono: las dos curvas se alinean en los medios (250 Hz a 4 kHz)
    double dr = 0.0, dm = 0.0;
    for (int b = 3; b <= 6; ++b) { dr += r[(size_t) b]; dm += m[(size_t) b]; }
    const double off = (dr - dm) / 4.0;
    for (int b = 0; b < kRefBands; ++b) diff[(size_t) b] = (float) (r[(size_t) b] - m[(size_t) b] - off);
    return true;
}

Changes SateliteProcessor::referenceMatch() const
{
    Changes ch;
    std::array<float, kRefBands> d {};
    if (! referenceDiff (d)) return ch;
    // mitad de la diferencia, como mucho ±3 dB: acerca el tono sin copiar la referencia
    const float low = juce::jlimit (-3.0f, 3.0f, 0.5f * (d[0] + d[1] + d[2]) / 3.0f);
    const float high = juce::jlimit (-3.0f, 3.0f, 0.5f * (d[7] + d[8]) / 2.0f);
    ch.push_back ({ "eq_on", 1.0f });
    ch.push_back ({ EqModule::bandId (0, "on"), 1.0f });
    ch.push_back ({ EqModule::bandId (0, "shape"), 0.0f });
    ch.push_back ({ EqModule::bandId (0, "freq"), 120.0f });
    ch.push_back ({ EqModule::bandId (0, "gain"), low });
    ch.push_back ({ EqModule::bandId (0, "q"), 0.7f });
    ch.push_back ({ EqModule::bandId (0, "ms"), 0.0f });
    ch.push_back ({ EqModule::bandId (0, "dyn"), 0.0f });
    ch.push_back ({ EqModule::bandId (3, "on"), 1.0f });
    ch.push_back ({ EqModule::bandId (3, "shape"), 2.0f });
    ch.push_back ({ EqModule::bandId (3, "freq"), 8000.0f });
    ch.push_back ({ EqModule::bandId (3, "gain"), high });
    ch.push_back ({ EqModule::bandId (3, "q"), 0.7f });
    ch.push_back ({ EqModule::bandId (3, "ms"), 0.0f });
    ch.push_back ({ EqModule::bandId (3, "dyn"), 0.0f });
    return ch;
}

// Pedidos en texto (página RED): las mismas reglas que el asistente, sin IA
juce::String SateliteProcessor::runCommand (const juce::String& text)
{
    const auto r = agentSubmit (text);
    lastMessage = r.reply.upToFirstOccurrenceOf ("\n", false, false);
    return r.reply;
}

//==============================================================================
// ASISTENTE: pedido -> plan exacto -> aplicar -> medir de nuevo -> informar
//==============================================================================
namespace
{
float paramTolerance (const juce::String& id)
{
    satelite::agent::Spec s;
    if (! satelite::agent::specFor (id, s)) return 0.05f;
    if (s.discrete) return 0.5f;
    return juce::jmax (0.06f, (s.hi - s.lo) * 0.002f);
}

juce::String lufsText (float v) { return v < -69.0f ? juce::String ("--") : juce::String (v, 1); }
juce::String signedDb (float v) { return (v >= 0.0f ? "+" : "") + juce::String (v, 1); }
} // namespace

std::vector<agent::Channel> SateliteProcessor::agentChannels()
{
    publish();
    publishParams();
    std::vector<agent::Channel> out;
    const auto& ob = octaveBands();
    if (slotIndex < 0)   // fuera de la Red: solo esta instancia
    {
        agent::Channel c;
        c.uid = uid; c.slot = -1; c.name = getInstanceName();
        c.type = getType(); c.level = getLevel(); c.group = getGroup();
        c.lufsOut = outLoudness.shortTerm.load(); c.lufsActive = measuredLufs(); c.muted = mute.on();
        for (auto* p : getParameters())
            if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
                c.params[rp->getParameterID()] = rp->convertFrom0to1 (rp->getValue());
        c.locked = lockedParams();
        out.push_back (c);
        return out;
    }
    for (int i : network->usedSlots())
    {
        auto& sl = network->slot (i);
        if (sl.type.load() == kMain) continue;   // el Main solo mide el master: no es un canal
        agent::Channel c;
        c.uid = sl.uid.load(); c.slot = i; c.serial = sl.serial.load();
        c.name = (i == slotIndex ? getInstanceName() : sl.name).trim();
        if (c.name.isEmpty()) c.name = "Pista " + juce::String (i + 1);
        c.type = juce::jlimit (0, (int) kTypes.size() - 1, sl.type.load());
        c.level = sl.level.load(); c.group = sl.group.load();
        c.lufsOut = sl.shortTermOut.load(); c.lufsActive = sl.activeLufs.load();
        c.gainDb = sl.gainDb.load(); c.peakDb = sl.outPeakDb.load();
        c.muted = sl.muted.load(); c.section = sl.section.load();
        for (int o = 0; o < 9; ++o) c.oct[(size_t) o] = sl.spectrum[(size_t) ob[(size_t) o]].load();
        {
            std::lock_guard<std::mutex> lk (sl.paramsMutex);
            for (auto& v : sl.params) c.params[v.first] = v.second;
        }
        if (i == slotIndex) c.locked = lockedParams();
        out.push_back (c);
    }
    return out;
}

SateliteProcessor::AgentResult SateliteProcessor::agentSubmit (const juce::String& text, const juce::String& raw, bool confirm)
{
    // un pedido nuevo cierra el anterior (el plan sin confirmar se cancela; la verificación se cierra con lo medido)
    if (agentRun.state == AgentRun::kAwaiting) agentDecide (false);
    else if (agentRun.state == AgentRun::kSettling) agentFinishNow();

    const auto chans = agentChannels();
    AgentRun run;
    auto& r = run.result;
    r.text = text;
    juce::String aiText;
    if (raw.isEmpty())
        run.plan = agent::planFromText (text, chans);
    else
    {
        const auto rep = orbita::copiloto::parseReply (200, raw);
        std::vector<agent::ToolCall> calls;
        for (auto& tu : rep.toolUses) calls.push_back ({ tu.id, tu.name, tu.input });
        run.plan = agent::planFromToolCalls (calls, chans);
        aiText = rep.text;
        if (calls.empty())   // respuesta en texto (una consulta): no hay cambios
        {
            r.source = "IA";
            r.reply = aiText.isNotEmpty() ? aiText : juce::String ("(sin respuesta)");
            r.finished = true;
            run.raw = raw;
            agentRun = std::move (run);
            agentLogWrite (agentRun.result);
            return agentRun.result;
        }
    }
    run.raw = raw;
    agent::enforce (run.plan, text, chans);

    // rango real de cada parámetro (todas las instancias tienen la misma definición)
    std::vector<agent::Action> ok;
    for (auto& a : run.plan.actions)
    {
        auto* p = apvts.getParameter (a.param);
        if (p == nullptr) { run.plan.notes.add (a.channel + ": " + a.param + u8 (" no existe")); continue; }
        const float v = p->convertFrom0to1 (p->convertTo0to1 (a.after));
        if ((a.after > a.before && v < a.before) || (a.after < a.before && v > a.before))
        {
            run.plan.notes.add (a.channel + ": " + agent::paramLabel (a.param) + u8 (" fuera de rango"));
            continue;
        }
        if (std::fabs (v - a.before) < 1.0e-4f && std::fabs (a.after - a.before) > 1.0e-4f) continue;
        a.after = v;
        ok.push_back (a);
    }
    run.plan.actions = ok;

    r.source = run.plan.source;
    r.actions = run.plan.actions;
    r.notes = run.plan.notes;
    r.question = run.plan.question;
    r.options = run.plan.options;
    for (auto& a : r.actions) r.lines.add (agent::describe (a));

    if (r.question.isNotEmpty())
    {
        r.reply = r.question;
        for (auto& o : r.options) r.reply << "\n- " << o;
        r.finished = true;
        agentRun = std::move (run);
        agentLogWrite (agentRun.result);
        return agentRun.result;
    }
    if (r.actions.empty() && run.plan.peakAdjust)
    {
        r.reply = aiText.isNotEmpty() ? aiText + "\n" : juce::String();
        if (slotIndex >= 0 && network->mainSlot.load() >= 0)
        {
            r.group = network->newRequestGroup();
            r.reply << u8 ("Ajusto los picos del master a -6 dBFS moviendo todos los canales la misma cantidad (el balance no cambia). ")
                    << masterStatus();
            network->requestPeakAdjust (u8 ("pedido al asistente"), uid, r.group);
        }
        else
            r.reply << u8 ("Para ajustar los picos del master a -6 dBFS falta un SATELITE de tipo \"Main (master)\" en el master de Ableton.");
        r.finished = true;
        agentRun = std::move (run);
        agentLogWrite (agentRun.result);
        return agentRun.result;
    }
    if (r.actions.empty())
    {
        r.reply = u8 ("No apliqu\xc3\xa9 ning\xc3\xban cambio.");
        if (! r.notes.isEmpty()) r.reply << "\n" << r.notes.joinIntoString ("\n");
        r.finished = true;
        agentRun = std::move (run);
        agentLogWrite (agentRun.result);
        return agentRun.result;
    }
    if (aiText.isNotEmpty()) r.reply = aiText + "\n";
    if (confirm)
    {
        r.pending = true;
        r.reply << u8 ("Plan listo (") << (int) r.actions.size() << u8 (" cambios). Confirm\xc3\xa1 para aplicarlo:\n") << r.lines.joinIntoString ("\n");
        run.state = AgentRun::kAwaiting;
        agentRun = std::move (run);
        return agentRun.result;
    }
    agentRun = std::move (run);
    agentExecute();
    return agentRun.result;
}

void SateliteProcessor::agentDecide (bool approve)
{
    if (agentRun.state != AgentRun::kAwaiting) return;
    agentRun.result.pending = false;
    if (approve) { agentExecute(); return; }
    agentRun.state = AgentRun::kIdle;
    agentRun.result.cancelled = agentRun.result.finished = true;
    agentRun.result.reply = u8 ("Plan cancelado: no se aplic\xc3\xb3 nada.");
    agentLogWrite (agentRun.result);
}

void SateliteProcessor::agentExecute()
{
    auto& run = agentRun;
    auto& r = run.result;
    const auto chans = agentChannels();
    r.group = slotIndex >= 0 ? network->newRequestGroup() : 0u;

    // foto para deshacer el pedido completo (con los valores de ahora: el plan pudo esperar el OK)
    Snapshot snap { u8 ("Asistente: ") + r.text.substring (0, 60), r.group, {} };
    std::vector<agent::Action> sent;
    for (auto a : run.plan.actions)
    {
        const auto* c = agent::findChannel (chans, a.uid);
        if (c == nullptr || (slotIndex >= 0 && c->serial != a.serial))
        {
            r.notes.add (a.channel + u8 (": el canal ya no est\xc3\xa1; no se aplic\xc3\xb3."));
            continue;
        }
        a.slot = c->slot;
        a.before = c->param (a.param, a.before);
        Snapshot::Entry* e = nullptr;
        for (auto& x : snap.entries) if (x.slot == a.slot) e = &x;
        if (e == nullptr) { snap.entries.push_back ({ a.slot, c->serial, {} }); e = &snap.entries.back(); }
        e->values.push_back ({ a.param, a.before });
        sent.push_back (a);
    }
    if (slotIndex >= 0 && ! snap.entries.empty()) network->pushSnapshot (std::move (snap));

    // medición de antes: los canales pedidos y los que se tocan
    run.probes.clear();
    run.othersBefore.clear();
    std::set<juce::uint32> probeIds (run.plan.targets.begin(), run.plan.targets.end());
    for (auto& a : sent) probeIds.insert (a.uid);
    const double now = nowMs();
    for (auto u : probeIds)
        if (const auto* c = agent::findChannel (chans, u); c != nullptr && c->slot >= 0)
        {
            auto& sl = network->slot (c->slot);
            const bool audible = now - sl.lastAudioMs.load() < 1500.0 && c->gainDb > -90.0f && c->lufsOut > -70.0f;
            run.probes.push_back ({ u, c->slot, c->serial, c->name, c->gainDb, c->lufsOut, sl.samplesDone.load(), audible, c->section });
        }
    for (auto& c : chans)
        if (probeIds.count (c.uid) == 0) run.othersBefore[c.uid] = c.params;

    // aplicar exactamente el plan (con origen IA: queda bloqueado para los procesos automáticos)
    for (auto& a : sent) setParamOf (a.slot, a.param, a.after, kOrigAi);

    r.actions = sent;
    r.lines.clear();
    for (auto& a : sent) r.lines.add (agent::describe (a));
    r.applied = ! sent.empty();
    r.reply << (sent.size() == 1 ? juce::String (u8 ("Apliqu\xc3\xa9 1 cambio:\n")) : u8 ("Apliqu\xc3\xa9 ") + juce::String ((int) sent.size()) + " cambios:\n")
            << r.lines.joinIntoString ("\n");
    if (! r.notes.isEmpty()) r.reply << u8 ("\nAvisos:\n") << r.notes.joinIntoString ("\n");
    r.details.clear();
    r.details.add (u8 ("Midiendo de nuevo para verificar (unos 4 segundos de audio)..."));
    run.state = AgentRun::kSettling;
    run.round = 0;
    run.stillTicks = 0;
    run.lastSamples = -1;
    if (sent.empty() || slotIndex < 0) agentVerify (true);

    if (copiloto != nullptr && run.lineId != 0)   // el plan esperaba el OK: la línea del chat se actualiza
    {
        const auto g = r.group;
        copiloto->updateLine (run.lineId, [g] (orbita::copiloto::Line& l) { l.tag = g; });
    }
}

void SateliteProcessor::agentFinishNow()
{
    if (agentRun.state == AgentRun::kSettling) agentVerify (true);
}

void SateliteProcessor::agentStep()
{
    auto& run = agentRun;
    if (run.state != AgentRun::kSettling || slotIndex < 0) return;
    const long long need = (long long) (3.5 * sr);
    long long total = 0;
    bool anyAudible = false, ready = true;
    for (auto& p : run.probes)
    {
        if (! p.audible) continue;
        anyAudible = true;
        const long long done = network->slot (p.slot).samplesDone.load() - p.samplesAt;
        total += done;
        if (done < need) ready = false;
    }
    if (total == run.lastSamples) ++run.stillTicks;
    else run.stillTicks = 0;
    run.lastSamples = total;
    if (! anyAudible) { if (++run.stillTicks > 3) agentVerify (true); return; }
    if (ready) agentVerify (false);
    else if (run.stillTicks > 30) agentVerify (true);   // el audio se cortó: se informa lo que se pudo medir
}

void SateliteProcessor::agentVerify (bool final)
{
    auto& run = agentRun;
    auto& r = run.result;
    const auto& plan = run.plan;
    const auto chans = agentChannels();
    const long long need = (long long) (3.5 * sr);
    juce::StringArray d;
    bool fail = false, unverified = false;

    // 1) cada parámetro llegó al canal pedido
    for (auto& a : r.actions)
    {
        const auto* c = agent::findChannel (chans, a.uid);
        if (c == nullptr) { d.add ("FALLA: " + a.channel + u8 (" ya no est\xc3\xa1 en la Red.")); fail = true; continue; }
        auto it = c->params.find (a.param);
        if (it == c->params.end()) continue;
        if (std::fabs (it->second - a.after) > paramTolerance (a.param))
        {
            d.add ("FALLA: " + c->label() + u8 (" \xc2\xb7 ") + agent::paramLabel (a.param) + u8 (" qued\xc3\xb3 en ") + agent::formatValue (a.param, it->second)
                   + " (el plan era " + agent::formatValue (a.param, a.after) + ").");
            fail = true;
        }
    }
    // 2) ningún otro canal cambió
    for (auto& ob : run.othersBefore)
    {
        const auto* c = agent::findChannel (chans, ob.first);
        if (c == nullptr) continue;
        juce::StringArray changed;
        for (auto& v : ob.second)
        {
            auto it = c->params.find (v.first);
            if (it != c->params.end() && std::fabs (it->second - v.second) > paramTolerance (v.first)) changed.add (agent::paramLabel (v.first));
        }
        if (! changed.isEmpty())
            d.add ("Ojo: en " + c->label() + u8 (" cambi\xc3\xb3 ") + changed.joinIntoString (", ") + u8 (" (no fue este pedido)."));
    }
    // 3) volumen de cada canal: antes -> después (ganancia del canal, sin importar qué parte del tema suena)
    struct Fix { const agent::Channel* c; float newFader; float delta; };
    std::vector<Fix> fixes;
    for (auto& p : run.probes)
    {
        const auto* c = agent::findChannel (chans, p.uid);
        if (c == nullptr) continue;
        const bool target = agent::hasTarget (plan, p.uid) || plan.targets.empty();
        bool muteAction = false, levelAction = false;
        for (auto& a : r.actions)
            if (a.uid == p.uid) { muteAction |= a.param == "mute"; levelAction |= agent::isLevelParam (a.param); }
        juce::String line = c->label() + ": ";
        const long long done = network->slot (p.slot).samplesDone.load() - p.samplesAt;
        if (muteAction) { d.add (line + (c->muted ? "muteado." : "sin mute.")); continue; }
        if (! p.audible || done < need || c->gainDb < -90.0f)
        {
            d.add (line + u8 ("no estaba sonando: el volumen no se pudo medir (sin verificar)."));
            if (target) unverified = true;
            continue;
        }
        const int wantSec = plan.section == "drop" ? MixModule::kSecDrop : plan.section == "break" ? MixModule::kSecBreak : 0;
        const float delta = c->gainDb - p.gainBefore;
        line << "LUFS " << lufsText (p.lufsBefore) << u8 (" \xe2\x86\x92 ") << lufsText (c->lufsOut) << " (ganancia del canal " << signedDb (delta) << " dB)";
        if (wantSec != 0 && c->section != wantSec)
        {
            d.add (line + u8 (". El pedido es para el ") + plan.section + u8 (" y ahora suena otra parte: se nota cuando suene el ") + plan.section + ".");
            if (target) unverified = true;
            continue;
        }
        if (! target) { d.add (line + u8 (" \xe2\x80\x94 le hace lugar al pedido.")); continue; }
        if (plan.mayLower.count (p.uid) > 0)
        {
            if (levelAction && delta > -0.3f) line << u8 (" \xe2\x80\x94 Ojo: la baja no se nota en la medici\xc3\xb3n.");
            d.add (line);
            continue;
        }
        if (plan.keepLevel && std::fabs (delta) > 1.0f)
            fixes.push_back ({ c, juce::jlimit (kFaderMin, kFaderMax, c->param ("fader") - juce::jlimit (-6.0f, 6.0f, delta)), delta });
        else if (! plan.keepLevel && delta < -0.5f)
            fixes.push_back ({ c, juce::jlimit (kFaderMin, kFaderMax, c->param ("fader") + juce::jlimit (0.0f, 6.0f, -delta + 0.2f)), delta });
        d.add (line + (plan.keepLevel ? u8 (" \xe2\x80\x94 tono: mismo volumen.") : u8 (" \xe2\x80\x94 igual o m\xc3\xa1s fuerte.")));
    }

    // compensación medida (como mucho 2 rondas, en el mismo pedido: se deshace junto)
    if (! fixes.empty() && ! final && run.round < 2)
    {
        Snapshot snap { u8 ("Asistente: compensaci\xc3\xb3n"), r.group, {} };
        for (auto& f : fixes)
        {
            snap.entries.push_back ({ f.c->slot, f.c->serial, { { "fader", f.c->param ("fader") } } });
            agent::Action a;
            a.tool = "set_volume"; a.uid = f.c->uid; a.slot = f.c->slot; a.serial = f.c->serial; a.channel = f.c->name;
            a.param = "fader"; a.before = f.c->param ("fader"); a.after = f.newFader; a.makeup = true;
            a.reason = plan.keepLevel ? u8 ("compensaci\xc3\xb3n: el tono cambi\xc3\xb3 el volumen ") + signedDb (f.delta) + " dB"
                                      : u8 ("correcci\xc3\xb3n: el canal pedido hab\xc3\xad" "a bajado ") + signedDb (f.delta) + " dB";
            bool merged = false;
            for (auto& x : r.actions)
                if (x.uid == a.uid && x.param == "fader") { x.after = a.after; x.reason << " + " << a.reason; merged = true; }
            if (! merged) r.actions.push_back (a);
            setParamOf (a.slot, "fader", a.after, kOrigAi);
        }
        if (slotIndex >= 0) network->pushSnapshot (std::move (snap));
        for (auto& p : run.probes) p.samplesAt = network->slot (p.slot).samplesDone.load();
        ++run.round;
        run.stillTicks = 0;
        r.lines.clear();
        for (auto& a : r.actions) r.lines.add (agent::describe (a));
        r.details = d;
        r.details.add (u8 ("Corrijo el volumen y vuelvo a medir..."));
        return;
    }
    if (! fixes.empty())
    {
        fail = true;
        for (auto& f : fixes)
            d.add ("FALLA: " + f.c->label() + (plan.keepLevel ? u8 (" no qued\xc3\xb3 con el mismo volumen (") : u8 (" qued\xc3\xb3 m\xc3\xa1s bajo (")) + signedDb (f.delta) + " dB).");
    }

    // 4) picos del master a -6 dBFS: después del pedido se mueven TODOS los faders lo mismo (lo pedido queda igual
    //    respecto de los demás). Lo hace la instancia Main; sin Main queda el aviso de headroom de siempre.
    const bool hasMain = slotIndex >= 0 && network->mainSlot.load() >= 0;
    if (r.applied && hasMain)
    {
        network->requestPeakAdjust (u8 ("pedido al asistente"), uid, r.group);
        d.add (u8 ("Ahora ajusto los picos del master a -6 dBFS moviendo todos los canales la misma cantidad (lo que pediste queda igual respecto de los dem\xc3\xa1s)."));
    }
    else if (r.applied)
    {
        const agent::Channel* bus = nullptr;
        for (auto& c : chans) if (c.type == kMixBus && ! agent::hasTarget (plan, c.uid)) bus = &c;
        bool hot = false;
        for (auto& p : run.probes)
            if (const auto* c = agent::findChannel (chans, p.uid); c != nullptr && agent::hasTarget (plan, p.uid) && c->peakDb > -1.0f) hot = true;
        if (bus != nullptr && bus->peakDb > -1.0f)
        {
            const float before = bus->param ("out_gain");
            const float after = juce::jmax (-24.0f, before - juce::jmax (0.5f, bus->peakDb + 1.0f));
            agent::Action a;
            a.tool = "set_volume"; a.uid = bus->uid; a.slot = bus->slot; a.serial = bus->serial; a.channel = bus->name;
            a.param = "out_gain"; a.before = before; a.after = after; a.makeup = true; a.reason = "headroom del bus de mezcla";
            if (slotIndex >= 0) network->pushSnapshot ({ u8 ("Asistente: headroom"), r.group, { { bus->slot, bus->serial, { { "out_gain", before } } } } });
            setParamOf (bus->slot, "out_gain", after, kOrigAi);
            r.actions.push_back (a);
            d.add (u8 ("Baj\xc3\xa9 la salida de ") + bus->label() + " " + signedDb (after - before) + u8 (" dB para dejar headroom (el pico llegaba a ")
                   + juce::String (bus->peakDb, 1) + u8 (" dBFS). Lo que pediste no se baj\xc3\xb3."));
        }
        else if (hot && bus == nullptr)
            d.add (u8 ("Ojo: el canal pedido pica cerca de 0 dBFS. Si hace falta, baj\xc3\xa1 el bus de mezcla (yo no lo bajo)."));
    }

    r.details = d;
    r.lines.clear();
    for (auto& a : r.actions) r.lines.add (agent::describe (a));
    r.failed = fail;
    r.verified = ! fail && ! unverified;
    r.finished = true;
    run.state = AgentRun::kIdle;
    const juce::String summary = fail ? u8 ("Hubo un problema al verificar el pedido (ver detalle).")
                               : unverified ? juce::String (u8 ("Aplicado. No se pudo verificar todo (ver detalle)."))
                                            : juce::String (u8 ("Verificado: cambi\xc3\xb3 el canal correcto, en la direcci\xc3\xb3n pedida."));
    r.details.insert (0, summary);
    lastMessage = summary;
    agentLogWrite (r);

    if (copiloto != nullptr && run.lineId != 0)
    {
        const auto det = r.details;
        std::vector<orbita::copiloto::Applied> ch;
        for (auto& a : r.actions)
        {
            orbita::copiloto::Applied x;
            x.target = a.channel + " (ID " + agent::uidText (a.uid) + ")";
            x.id = a.param; x.name = agent::paramLabel (a.param); x.reason = a.reason;
            x.before = a.before; x.after = a.after;
            x.beforeText = agent::formatValue (a.param, a.before); x.afterText = agent::formatValue (a.param, a.after);
            ch.push_back (x);
        }
        copiloto->updateLine (run.lineId, [det, ch] (orbita::copiloto::Line& l) { l.details = det; if (! l.undone) l.changes = ch; });
        copiloto->addNote (u8 ("(Verificaci\xc3\xb3n del pedido anterior: ") + det.joinIntoString (" | ") + ")");
        run.lineId = 0;
    }
    if (onAgentUpdate) onAgentUpdate (r);
}

bool SateliteProcessor::agentUndo (juce::uint32 group)
{
    if (group == 0 || slotIndex < 0) return false;
    if (agentRun.state == AgentRun::kSettling && agentRun.result.group == group)
    {
        agentRun.state = AgentRun::kIdle;
        agentRun.result.finished = true;
        agentRun.result.details.add (u8 ("Pedido deshecho."));
    }
    const bool ok = network->undoGroup (group).isNotEmpty();
    applyCommands();
    return ok;
}

void SateliteProcessor::agentLogWrite (const AgentResult& r)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("hora", juce::Time::getCurrentTime().toISO8601 (true));
    o->setProperty ("instancia", getInstanceName() + " (ID " + getUidText() + ")");
    o->setProperty ("pedido", r.text);
    o->setProperty ("origen", r.source);
    o->setProperty ("respuesta_ia", agentRun.raw.substring (0, 30000));
    o->setProperty ("plan", agent::planToJson (agentRun.plan));
    juce::Array<juce::var> acts;
    for (auto& a : r.actions)
    {
        auto* x = new juce::DynamicObject();
        x->setProperty ("canal_id", agent::uidText (a.uid));
        x->setProperty ("canal", a.channel);
        x->setProperty ("parametro", a.param);
        x->setProperty ("antes", a.before);
        x->setProperty ("despues", a.after);
        x->setProperty ("motivo", a.reason);
        x->setProperty ("compensacion", a.makeup);
        acts.add (juce::var (x));
    }
    o->setProperty ("aplicado", acts);
    juce::Array<juce::var> meas;
    for (auto& s : r.details) meas.add (s);
    o->setProperty ("mediciones", meas);
    o->setProperty ("resultado", r.cancelled ? "cancelado" : r.question.isNotEmpty() ? "pregunta" : r.failed ? "falla"
                                 : r.verified ? "verificado" : r.applied ? "sin verificar" : "sin cambios");
    const juce::var entry (o);
    agentLog.add (entry);
    if (agentLog.size() > 50) agentLog.remove (0);

    auto f = agentLogFile;
    if (f == juce::File())
        f = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("ORBITA").getChildFile ("satelite-asistente.jsonl");
    f.getParentDirectory().createDirectory();
    if (f.getSize() > 4 * 1024 * 1024) f.deleteFile();   // no crece sin límite
    f.appendText (juce::JSON::toString (entry, true) + "\n", false, false, "\n");
}

//==============================================================================
// COPILOTO (Etapa 3, opcional): el chat con Claude usa el mismo asistente (herramientas con rangos,
// canales por ID estable, reglas de intención, verificación). Sin clave configurada usa las reglas locales.
//==============================================================================
bool SateliteProcessor::copilotoAllows (const juce::String& id)
{
    // solo a mano: A/B, polaridad, retardo de fase, escucha de la referencia y fuerza del balance
    static const juce::StringArray manualOnly { "ab", "pol", "phase_delay", "ref_on", "bal_strength" };
    return ! manualOnly.contains (id);
}

void SateliteProcessor::publishParams()
{
    if (slotIndex < 0) return;
    std::vector<std::pair<juce::String, float>> v;
    v.reserve (200);
    for (auto* p : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p); rp != nullptr && copilotoAllows (rp->getParameterID()))
            v.push_back ({ rp->getParameterID(), rp->convertFrom0to1 (rp->getValue()) });
    auto& s = network->slot (slotIndex);
    std::lock_guard<std::mutex> lk (s.paramsMutex);
    s.params.swap (v);
}

juce::String SateliteProcessor::slotLabel (int i) const
{
    if (i < 0 || slotIndex < 0) return getInstanceName().trim();
    auto n = (i == slotIndex ? getInstanceName() : network->slot (i).name).trim();
    if (n.isEmpty()) n = "Pista " + juce::String (i + 1);
    return n + " (ID " + agent::uidText (network->slot (i).uid.load()) + ")";
}

std::vector<orbita::copiloto::ParamInfo> SateliteProcessor::copilotoCatalog()
{
    orbita::copiloto::CatalogRules rules;
    rules.allow = [] (const juce::String& id) { return copilotoAllows (id); };
    return orbita::copiloto::catalogFromApvts (apvts, rules, slotLabel (slotIndex));
}

juce::String SateliteProcessor::copilotoContext() const
{
    auto* self = const_cast<SateliteProcessor*> (this);
    const auto chans = self->agentChannels();
    juce::String s;
    s << "Esta instancia: " << slotLabel (slotIndex) << "\n";
    s << masterStatus() << u8 (" (regla: el pico del master queda en -6 dBFS; el plugin lo ajusta solo despu\xc3\xa9s de cada pedido)\n");
    if (hostBpm.load() > 0.0) s << "BPM de Ableton: " << juce::String (hostBpm.load(), 1) << "\n";
    static const char* secName[] { "-", "drop", "break" };
    s << u8 ("Parte del tema que suena ahora: ") << secName[juce::jlimit (0, 2, mix.section.load())] << "\n\n";
    s << u8 ("Tabla de canales (ID | nombre | nivel | tipo | grupo | LUFS activo de entrada | LUFS corto plazo de salida | pico de salida dBFS | fader dB | mute | bloqueados por la IA):\n");
    for (auto& c : chans)
    {
        const int lvl = juce::jlimit (0, 1, c.level), grp = juce::jlimit (0, (int) kGroups.size() - 1, c.group);
        s << agent::uidText (c.uid) << " | " << c.name << " | " << kLevels[(size_t) lvl] << " | " << kTypes[(size_t) c.type].name << " | " << u8 (kGroups[(size_t) grp])
          << " | " << lufsText (c.lufsActive) << " | " << lufsText (c.lufsOut) << " | " << lufsText (c.peakDb)
          << " | " << juce::String (c.param ("fader"), 1) << " | " << (c.muted ? "muteado" : "no")
          << " | " << (c.locked.isEmpty() ? juce::String ("-") : c.locked.joinIntoString (",")) << "\n";
    }
    s << u8 ("\nPar\xc3\xa1metros actuales por canal:\n");
    for (auto& c : chans)
    {
        s << agent::uidText (c.uid) << " " << c.name << ": ";
        juce::StringArray parts;
        for (auto& sp : agent::specs())
            if (c.params.count (sp.id) > 0) parts.add (juce::String (sp.id) + "=" + agent::formatValue (sp.id, c.param (sp.id)));
        for (int b = 0; b < 4; ++b)
        {
            const auto id = [b] (const char* w) { return "eq" + juce::String (b + 1) + "_" + w; };
            if (c.param (id ("on")) > 0.5f)
                parts.add ("eq banda " + juce::String (b + 1) + "=" + agent::formatValue (id ("shape"), c.param (id ("shape"))) + " "
                           + agent::formatValue (id ("freq"), c.param (id ("freq"))) + " " + agent::formatValue (id ("gain"), c.param (id ("gain")))
                           + " Q " + juce::String (c.param (id ("q")), 2));
            else parts.add ("eq banda " + juce::String (b + 1) + "=apagada");
        }
        s << parts.joinIntoString ("; ") << "\n";
    }
    s << u8 ("\nEspectro de salida por octava (dB; 63 125 250 500 1k 2k 4k 8k 16k Hz):\n");
    for (auto& c : chans)
    {
        if (c.oct[4] <= -99.0f) continue;
        s << agent::uidText (c.uid) << " " << c.name << ":";
        for (auto v : c.oct) s << " " << juce::String (juce::roundToInt (v));
        s << "\n";
    }
    s << u8 ("\nBalance de referencia por tipo (LU relativos al kick): ");
    for (size_t t = 0; t < kTypes.size(); ++t)
        s << kTypes[t].name << " " << juce::String (kTypes[t].relLu, 1) << (t + 1 < kTypes.size() ? ", " : "\n");
    return s;
}

orbita::copiloto::Handled SateliteProcessor::copilotoHandle (const juce::String& raw, const juce::String& text, int lineId)
{
    using namespace orbita::copiloto;
    const bool confirm = copiloto != nullptr && copiloto->getSettings().confirm;
    const auto r = agentSubmit (text, raw, confirm);
    Handled h;
    h.line.kind = Line::assistant;
    h.line.text = r.reply;
    if (r.applied || r.pending)
        for (auto& a : r.actions)
        {
            Applied x;
            x.target = a.channel + " (ID " + agent::uidText (a.uid) + ")";
            x.id = a.param; x.name = agent::paramLabel (a.param); x.reason = a.reason;
            x.before = a.before; x.after = a.after;
            x.beforeText = agent::formatValue (a.param, a.before); x.afterText = agent::formatValue (a.param, a.after);
            h.line.changes.push_back (x);
        }
    h.line.tag = r.group;
    h.line.awaitingApproval = r.pending;
    h.line.applied = r.applied;
    h.line.details = r.details;
    if (! r.finished || r.pending) agentRun.lineId = lineId;

    juce::String res;
    if (r.question.isNotEmpty()) res = u8 ("No se aplic\xc3\xb3 nada: se le pregunt\xc3\xb3 al productor: ") + r.question;
    else if (r.pending) res = u8 ("Plan mostrado al productor; se aplica solo si lo confirma:\n") + r.lines.joinIntoString ("\n");
    else if (r.applied) res = u8 ("Aplicado exactamente esto (la verificaci\xc3\xb3n llega en el pr\xc3\xb3ximo mensaje):\n") + r.lines.joinIntoString ("\n");
    else res = u8 ("No se aplic\xc3\xb3 ning\xc3\xban cambio.");
    if (! r.notes.isEmpty()) res << u8 ("\nRechazado o corregido por las reglas del plugin:\n") << r.notes.joinIntoString ("\n");
    if (raw.isNotEmpty())
        for (auto& tu : parseReply (200, raw).toolUses) h.results.push_back ({ tu.id, res });
    return h;
}

orbita::copiloto::Engine& SateliteProcessor::getCopiloto()
{
    if (copiloto == nullptr)
    {
        orbita::copiloto::Host h;
        h.role = "SATELITE";
        h.system = agent::systemPrompt();
        h.tools = [] { return agent::toolDefinitions(); };
        h.context = [this] { return copilotoContext(); };
        h.catalog = [] { return std::vector<orbita::copiloto::ParamInfo>(); };   // las herramientas propias traen los rangos
        h.handle = [this] (const orbita::copiloto::Reply& rep, const juce::String& text, int lineId) { return copilotoHandle (rep.raw, text, lineId); };
        h.offline = [this] (const juce::String& text, int lineId) { return copilotoHandle ({}, text, lineId); };
        h.decide = [this] (bool approve) { agentDecide (approve); };
        h.undoTag = [this] (juce::uint32 g) { return agentUndo (g); };
        h.undo = [this] { return slotIndex >= 0 && network->undo().isNotEmpty(); };
        copiloto = std::make_unique<orbita::copiloto::Engine> (std::move (h));
    }
    return *copiloto;
}

//==============================================================================
// PICO DEL MASTER a -6 dBFS
//
// La instancia Main (en el master de Ableton) mide el pico del tema completo por posición (MasterPeaks).
// Cuando se le pide (Analizar, un pedido al asistente o el botón) calcula cuánto le falta o sobra al pico para
// llegar a -6 dBFS y mueve EXACTAMENTE esa cantidad el fader de salida de todas las instancias que suman directo
// al master. Ningún canal se lleva a -6: todos se mueven lo mismo, así que el balance queda idéntico y no se toca
// nada más (ni EQ, ni compresión, ni limitador). Después vuelve a medir y, si no quedó en -6 ± 0,5 dB, corrige.
//==============================================================================
void SateliteProcessor::pushPeakItem (long long seg, float pk)
{
    int s1, n1, s2, n2;
    peakFifo.prepareToWrite (1, s1, n1, s2, n2);
    if (n1 > 0) peakItems[(size_t) s1] = { seg, pk, mainSamples };
    else if (n2 > 0) peakItems[(size_t) s2] = { seg, pk, mainSamples };
    peakFifo.finishedWrite (n1 + n2);
}

void SateliteProcessor::requestPeakAdjust (const juce::String& reason, juce::uint32 group)
{
    if (slotIndex < 0) { lastMessage = u8 ("Fuera de la Red: no se puede ajustar el master"); return; }
    if (network->mainSlot.load() < 0)
    {
        lastPeakReport = u8 ("Para ajustar los picos del master a -6 dBFS pon\xc3\xa9 un SATELITE en el master de Ableton (al final de la cadena) "
                             "y eleg\xc3\xad el tipo \"Main (master)\". Solo mide: no cambia el sonido.");
        lastMessage = u8 ("Falta la instancia Main en el master para ajustar los picos");
        if (copiloto != nullptr) copiloto->postInfo (lastPeakReport);
        return;
    }
    network->requestPeakAdjust (reason, uid, group != 0 ? group : network->newRequestGroup());
}

std::vector<int> SateliteProcessor::peakTargets()
{
    // las instancias que suman directo al master: el bus de mezcla si hay; si no, los buses y los canales sin bus
    std::vector<int> out;
    std::vector<BalanceEntry> entries;
    for (int i : network->usedSlots())
    {
        auto& s = network->slot (i);
        if (s.type.load() == kMain) continue;
        BalanceEntry e; e.id = i; e.level = s.level; e.type = s.type; e.group = s.group;
        entries.push_back (e);
    }
    for (auto& e : entries) if (e.type == kMixBus) out.push_back (e.id);
    if (! out.empty()) return out;
    for (auto& e : entries) if (balanceSetOf (e, entries) == 0) out.push_back (e.id);
    return out;
}

juce::String SateliteProcessor::masterStatus() const
{
    if (slotIndex < 0) return {};
    if (network->mainSlot.load() < 0) return u8 ("Master: sin instancia Main");
    const float pk = network->masterPeakDb.load();
    if (pk < -90.0f) return u8 ("Master: esperando audio");
    const float diff = kMasterTargetDb - pk;
    juce::String s = "Master: pico " + juce::String (pk, 1) + " dBFS";
    if (std::fabs (diff) <= kMasterTolDb) s << u8 (" \xc2\xb7 en -6");
    else s << (diff < 0 ? u8 (" \xc2\xb7 sobran ") : u8 (" \xc2\xb7 faltan ")) << juce::String (std::fabs (diff), 1) << " dB";
    if (network->masterEstimated.load()) s << " (estimado)";
    const int busy = network->peakBusy.load();
    if (busy == 1) s << u8 (" \xc2\xb7 esperando que suene para ajustar");
    else if (busy == 2) s << u8 (" \xc2\xb7 verificando");
    return s;
}

void SateliteProcessor::masterTick()
{
    if (slotIndex < 0) return;
    if (! isMain.load())
    {
        int me = slotIndex;
        if (network->mainSlot.compare_exchange_strong (me, -1)) { network->masterPeakDb = -100.0f; network->peakBusy = 0; }
        return;
    }
    int none = -1;
    network->mainSlot.compare_exchange_strong (none, slotIndex);
    if (network->mainSlot.load() != slotIndex)
    {
        lastMessage = u8 ("Ya hay otra instancia Main en la Red: esta no mide");
        return;
    }

    // lo medido en el hilo de audio
    int s1, n1, s2, n2;
    const int ready = peakFifo.getNumReady();
    peakFifo.prepareToRead (ready, s1, n1, s2, n2);
    for (int k = 0; k < n1 + n2; ++k)
    {
        const auto& it = peakItems[(size_t) (k < n1 ? s1 + k : s2 + k - n1)];
        if (it.stamp >= ignoreUntil) master.add (it.seg, it.peakDb);
    }
    peakFifo.finishedRead (n1 + n2);
    const long long now = mainSamplesNow.load();

    // la mezcla cambió (pedido, Analizar, una perilla): lo medido queda viejo hasta que se vuelva a escuchar
    const auto ms = network->mixSerial.load();
    if (ms != seenMixSerial)
    {
        seenMixSerial = ms;
        master.markStale();
        ignoreUntil = now + (long long) (0.3 * sr);
    }

    bool est = false;
    const float pk = master.peak (&est);
    network->masterPeakDb = pk;
    network->masterEstimated = est && master.staleCount() > 0;
    network->masterCoverage = master.coverage();
    network->masterSongSeconds = master.seconds();

    Network::PeakRequest rq;
    if (network->takePeakRequest (seenPeakReq, rq))
    {
        peakPending = rq;
        peakState = 1;
        peakCorrections = 0;
    }

    const int heard = (int) master.diffs.size();   // tramos vueltos a escuchar desde el último cambio
    if (peakState == 1)
    {
        // hace falta: algo medido y, si la mezcla cambió, volver a escuchar al menos 2 s (lo demás se estima)
        if (pk > -90.0f && (master.staleCount() == 0 || heard >= 20))
            masterAdjust (false);
    }
    else if (peakState == 2)
    {
        // verificación: cuando se volvió a escuchar el tema completo (con medio tema la estimación puede engañar
        // y corregir de más; así no puede oscilar)
        const bool full = master.staleCount() == 0 && master.freshCount() > 0;
        if (full)
        {
            const float after = master.peak();
            const bool ok = std::fabs (after - kMasterTargetDb) <= kMasterTolDb;
            if (ok)
            {
                network->postPeakReport (u8 ("Verificado en el tema completo: el master pica en ") + juce::String (after, 1)
                                         + u8 (" dBFS (objetivo -6 \xc2\xb1 0,5)."), peakPending.requester);
                peakState = 0;
            }
            else if (peakCorrections < 2)
            {
                network->postPeakReport (u8 ("El master qued\xc3\xb3 en ") + juce::String (after, 1) + u8 (" dBFS: corrijo."), peakPending.requester);
                masterAdjust (true);
            }
            else
            {
                network->postPeakReport (u8 ("Ojo: el master qued\xc3\xb3 en ") + juce::String (after, 1)
                                         + u8 (" dBFS y no llega a -6 (\xc2\xbfhay un limitador o compresor en el master antes del Main?)."), peakPending.requester);
                peakState = 0;
            }
        }
    }
    network->peakBusy = peakState;
}

void SateliteProcessor::masterAdjust (bool correction)
{
    const float before = master.peak();
    const float want = kMasterTargetDb - before;
    auto chans = agentChannels();
    const auto targets = peakTargets();
    std::vector<const agent::Channel*> tg;
    float lo = -1000.0f, hi = 1000.0f;
    for (int s : targets)
        for (auto& c : chans)
            if (c.slot == s)
            {
                tg.push_back (&c);
                lo = juce::jmax (lo, kFaderMin - c.param ("fader"));
                hi = juce::jmin (hi, kFaderMax - c.param ("fader"));
            }
    if (tg.empty())
    {
        network->postPeakReport (u8 ("No hay canales para ajustar el master."), peakPending.requester);
        peakState = 0;
        return;
    }
    const float shift = juce::jlimit (lo, hi, want);
    if (std::fabs (want) > 0.2f && std::fabs (shift) < 0.05f)
    {
        network->postPeakReport (u8 ("Picos del master: ") + juce::String (before, 1) + u8 (" dBFS. No puedo moverlos ") + juce::String (want, 1)
                                 + u8 (" dB: alg\xc3\xban fader de salida ya est\xc3\xa1 en su l\xc3\xadmite (-48 / +12 dB). Revis\xc3\xa1 el nivel de entrada (trim)."),
                                 peakPending.requester);
        peakState = 0;
        return;
    }
    if (std::fabs (want) <= 0.2f)
    {
        const bool estimated = master.staleCount() > 0;
        network->postPeakReport (u8 ("Picos del master: ") + juce::String (before, 1) + u8 (" dBFS, ya est\xc3\xa1 en -6 (\xc2\xb1 0,2). No muevo nada.")
                                 + (estimated ? u8 (" (Estimado: lo confirmo cuando suene el tema completo.)") : juce::String()), peakPending.requester);
        peakState = estimated ? 2 : 0;   // con medio tema escuchado puede engañar: se verifica igual
        return;
    }

    Snapshot snap { u8 ("Picos del master a -6 dBFS"), peakPending.group, {} };
    juce::StringArray lines;
    for (auto* c : tg)
    {
        const float f0 = c->param ("fader"), f1 = f0 + shift;
        snap.entries.push_back ({ c->slot, c->serial, { { "fader", f0 } } });
        setParamOf (c->slot, "fader", f1, kOrigPeak);
        lines.add (c->label() + ": fader " + juce::String (f0, 1) + u8 (" \xe2\x86\x92 ") + juce::String (f1, 1) + " dB");
    }
    network->pushSnapshot (std::move (snap));
    master.shift (shift);      // todos los faders se movieron lo mismo: el master se mueve exactamente eso
    master.markStale();        // y se verifica escuchando
    ignoreUntil = mainSamplesNow.load() + (long long) (0.3 * sr);
    if (correction) ++peakCorrections;
    peakInterimDone = false;

    juce::String rep;
    rep << (correction ? u8 ("Correcci\xc3\xb3n de picos del master: ") : u8 ("Picos del master: "))
        << juce::String (before, 1) << u8 (" \xe2\x86\x92 ") << juce::String (before + shift, 1) << " dBFS. "
        << (tg.size() == 1 ? u8 ("Mov\xc3\xad ") : u8 ("Mov\xc3\xad todos los canales "))
        << (shift > 0 ? "+" : "") << juce::String (shift, 1) << u8 (" dB con el fader de salida (el balance no cambia).");
    if (std::fabs (shift - want) > 0.05f)
        rep << u8 (" No pude mover los ") << juce::String (want, 1) << u8 (" dB completos: alg\xc3\xban fader lleg\xc3\xb3 a su l\xc3\xadmite.");
    rep << "\n" << lines.joinIntoString ("\n");
    network->postPeakReport (rep, peakPending.requester);
    peakState = 2;
}
