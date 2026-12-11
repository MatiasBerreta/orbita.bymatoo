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
    if (slotIndex >= 0)
        network->slot (slotIndex).name = getInstanceName();
    startTimerHz (15);
}

SateliteProcessor::~SateliteProcessor()
{
    stopTimer();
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

    if (resetRequested.exchange (false))
    {
        inLoudness.resetAll();
        inPeakMax.store (0.0f);
        activeSeconds.store (0.0f);
        activeHold = 0.0;
    }

    // ---- medición de entrada (antes del trim)
    inLoudness.process (main.getArrayOfReadPointers(), numCh, n);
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
        network->slot (slotIndex).lastAudioMs.store (nowMs());
}

//==============================================================================
juce::String SateliteProcessor::getInstanceName() const { return apvts.state.getProperty ("name", "SATELITE").toString(); }

void SateliteProcessor::setInstanceName (const juce::String& n, bool userEdited)
{
    const auto cleanName = n.trim().substring (0, 40);
    if (cleanName.isEmpty()) return;
    apvts.state.setProperty ("name", cleanName, nullptr);
    if (userEdited) apvts.state.setProperty ("nameSet", true, nullptr);
    if (! (bool) apvts.state.getProperty ("typeSet", false))
    {
        const int t = guessType (cleanName, getType());
        apvts.state.setProperty ("type", t, nullptr);
        if (t == kMixBus) apvts.state.setProperty ("level", (int) kBus, nullptr);
        apvts.state.setProperty ("group", defaultGroupFor (t), nullptr);
    }
}

void SateliteProcessor::updateTrackProperties (const TrackProperties& p)
{
    const juce::SpinLock::ScopedLockType lk (trackLock);
    if (p.name.isNotEmpty()) pendingTrackName = p.name;
    if (! p.colour.isTransparent()) pendingTrackColour = p.colour.getARGB();
    trackDirty = true;
}

void SateliteProcessor::setParam (const juce::String& id, float value)
{
    if (auto* p = apvts.getParameter (id))
    {
        const float v = p->convertTo0to1 (value);
        if (std::fabs (p->getValue() - v) < 1.0e-6f) return;
        p->beginChangeGesture();
        p->setValueNotifyingHost (v);
        p->endChangeGesture();
    }
}

void SateliteProcessor::setParamOf (int s, const juce::String& id, float value)
{
    if (s == slotIndex) setParam (id, value);
    else if (s >= 0) network->send (s, id, value);
}

void SateliteProcessor::applyChanges (const Changes& changes)
{
    for (auto& c : changes) setParam (c.first, c.second);
}

//==============================================================================
void SateliteProcessor::resetMeasurement()
{
    trimAtMeasure = trim();
    activeSeconds.store (0.0f);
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
    for (auto& c : network->takeCommands (slotIndex))
        if (apvts.getParameter (c.first) != nullptr)
            setParam (c.first, c.second);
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
    s.activeLufs = inLoudness.integrated.load();
    s.shortTermOut = outLoudness.shortTerm.load();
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
    c.activeLufs = inLoudness.integrated.load();
    c.peakDb = satk::gainToDb (inPeakMax.load());
    c.trimDb = trim();
    c.levelOffset = trim() - trimAtMeasure;
    c.noiseP10 = clean.gate.percentileDb (0.10) + c.levelOffset;
    c.levelP90 = clean.gate.percentileDb (0.90) + c.levelOffset;
    c.state = const_cast<juce::AudioProcessorValueTreeState*> (&apvts);
    c.bpm = hostBpm.load();
    return c;
}

void SateliteProcessor::runAuto (int modules, const juce::String& label, juce::uint32 group)
{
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

    if (all.empty()) return;
    Snapshot snap { label, group, {} };
    Snapshot::Entry e { slotIndex, slotIndex >= 0 ? network->slot (slotIndex).serial.load() : 0u, {} };
    for (auto& c : all) e.values.push_back ({ c.first, getParam (c.first) });
    snap.entries.push_back (std::move (e));
    if (slotIndex >= 0) network->pushSnapshot (std::move (snap));
    applyChanges (all);
    lastMessage = label;
}

void SateliteProcessor::tick()
{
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
        resetMeasurement();
        analyzeState = kMeasuring;
        analyzeProgress = 0.0f;
    }

    // gain staging automático de esta instancia sola
    const bool ta = trimAuto.on();
    if (ta && ! lastTrimAuto) { resetMeasurement(); trimAutoState = 1; }
    if (! ta) trimAutoState = 0;
    lastTrimAuto = ta;
    if (trimAutoState == 1 && analyzeState != kMeasuring && activeSeconds.load() >= 6.0f)
    {
        const float t0 = trim(), f0 = fader();
        const float t1 = gainStagingTrim (inLoudness.integrated.load(), satk::gainToDb (inPeakMax.load()));
        if (slotIndex >= 0)
            network->pushSnapshot ({ "Gain staging: " + getInstanceName(), 0,
                                     { { slotIndex, network->slot (slotIndex).serial.load(), { { "trim", t0 }, { "fader", f0 } } } } });
        setParam ("trim", t1);
        setParam ("fader", juce::jlimit (kFaderMin, kFaderMax, f0 - (t1 - t0)));   // el nivel de salida no cambia
        lastMessage = "Gain staging listo: trim " + juce::String (t1, 1) + " dB";
        trimAutoState = 2;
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

    publish();
}

std::vector<BalanceEntry> SateliteProcessor::collectEntries()
{
    std::vector<BalanceEntry> v;
    for (int i : network->usedSlots())
    {
        auto& s = network->slot (i);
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
        if (withGainStaging && std::fabs (newTrims[k] - s.trimDb.load()) > 0.05f) network->send (e.id, "trim", newTrims[k]);
        if (std::fabs (newFader - s.faderDb.load()) > 0.05f) { network->send (e.id, "fader", newFader); ++changed; }
    }
    network->pushSnapshot (std::move (snap));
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
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void SateliteProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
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

juce::String SateliteProcessor::runCommand (const juce::String& text)
{
    auto current = [this] (int s, const juce::String& id) -> float
    {
        if (s == slotIndex) return getParam (id);
        auto& sl = network->slot (s);
        if (id == "fader") return sl.faderDb.load();
        if (id == "sec_drop") return sl.secDropDb.load();
        if (id == "sec_break") return sl.secBreakDb.load();
        return 0.0f;
    };
    const auto res = assistant::parse (text, *network, current);
    if (res.actions.empty()) { lastMessage = res.reply; return res.reply; }

    // foto para deshacer (los valores de antes de cada instancia tocada)
    Snapshot snap { "Pedido: " + text, 0, {} };
    for (auto& a : res.actions)
    {
        Snapshot::Entry* e = nullptr;
        for (auto& x : snap.entries) if (x.slot == a.slot) e = &x;
        if (e == nullptr)
        {
            snap.entries.push_back ({ a.slot, network->slot (a.slot).serial.load(), {} });
            e = &snap.entries.back();
        }
        const float old = a.id == "mute" ? (a.slot == slotIndex ? getParam ("mute") : (network->slot (a.slot).muted.load() ? 1.0f : 0.0f))
                        : a.id == "sec_on" ? (a.slot == slotIndex ? getParam ("sec_on") : (network->slot (a.slot).secOn.load() ? 1.0f : 0.0f))
                                           : current (a.slot, a.id);
        e->values.push_back ({ a.id, old });
    }
    network->pushSnapshot (std::move (snap));
    for (auto& a : res.actions) setParamOf (a.slot, a.id, a.value);
    lastMessage = res.reply;
    return res.reply;
}
