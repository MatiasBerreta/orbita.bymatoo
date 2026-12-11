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
    trim = apvts.getRawParameterValue ("trim");
    trimAuto = apvts.getRawParameterValue ("trim_auto");
    pol = apvts.getRawParameterValue ("pol");
    fader = apvts.getRawParameterValue ("fader");
    mute = apvts.getRawParameterValue ("mute");
    strength = apvts.getRawParameterValue ("bal_strength");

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

void SateliteProcessor::prepareToPlay (double sampleRate, int)
{
    sr = sampleRate;
    inLoudness.prepare (sr);
    outLoudness.prepare (sr);
    gain.reset (sr, 0.02);
    const float g = faderToGain (fader->load()) * juce::Decibels::decibelsToGain (trim->load()) * (pol->load() > 0.5f ? -1.0f : 1.0f)
                    * (mute->load() > 0.5f ? 0.0f : 1.0f);
    gain.setCurrentAndTargetValue (g);
    holdTimerMs[0] = holdTimerMs[1] = 0.0;
    setLatencySamples (0);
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

    if (resetRequested.exchange (false))
    {
        inLoudness.resetAll();
        inPeakMax.store (0.0f);
        activeSeconds.store (0.0f);
        activeHold = 0.0;
    }

    // ---- medición de entrada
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

    // ---- trim + polaridad + fader + mute en una sola rampa (pasa por cero sin clicks)
    const float target = faderToGain (fader->load()) * juce::Decibels::decibelsToGain (trim->load())
                         * (pol->load() > 0.5f ? -1.0f : 1.0f) * (mute->load() > 0.5f ? 0.0f : 1.0f);
    gain.setTargetValue (target);
    if (gain.isSmoothing())
    {
        for (int i = 0; i < n; ++i)
        {
            const float g = gain.getNextValue();
            for (int ch = 0; ch < numCh; ++ch)
                main.getWritePointer (ch)[i] *= g;
        }
    }
    else
    {
        main.applyGain (0, n, gain.getTargetValue());
    }

    // ---- medición de salida
    outLoudness.process (main.getArrayOfReadPointers(), numCh, n);
    const double blockMs = 1000.0 * n / sr;
    for (int ch = 0; ch < 2; ++ch)
    {
        const float mag = main.getMagnitude (juce::jmin (ch, numCh - 1), 0, n);
        const float db = satk::gainToDb (mag);
        const float decayed = outMeterDb[(size_t) ch].load() - (float) (20.0 * n / sr);
        outMeterDb[(size_t) ch].store (juce::jmax (db, decayed, -100.0f));
        holdTimerMs[ch] += blockMs;
        if (db >= outPeakHoldDb[(size_t) ch].load() || holdTimerMs[ch] > 1500.0)
        {
            outPeakHoldDb[(size_t) ch].store (db);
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
    const auto clean = n.trim().substring (0, 40);
    if (clean.isEmpty()) return;
    apvts.state.setProperty ("name", clean, nullptr);
    if (userEdited) apvts.state.setProperty ("nameSet", true, nullptr);
    if (! (bool) apvts.state.getProperty ("typeSet", false))
    {
        const int t = guessType (clean, getType());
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

void SateliteProcessor::setFaderOf (int s, float db)
{
    db = juce::jlimit (kFaderMin, kFaderMax, db);
    if (s == slotIndex) setParam ("fader", db);
    else if (s >= 0) network->slot (s).cmdFaderDb.store (db);
}

void SateliteProcessor::setMuteOf (int s, bool m)
{
    if (s == slotIndex) setParam ("mute", m ? 1.0f : 0.0f);
    else if (s >= 0) network->slot (s).cmdMute.store (m ? 1 : 0);
}

//==============================================================================
void SateliteProcessor::resetMeasurement()
{
    activeSeconds.store (0.0f);
    inPeakMax.store (0.0f);
    resetRequested.store (true);
}

void SateliteProcessor::applyCommands()
{
    if (slotIndex < 0) return;
    auto& s = network->slot (slotIndex);
    const float t = s.cmdTrimDb.exchange (kNoCmd);
    if (t > kNoCmd + 1.0f) setParam ("trim", juce::jlimit (-24.0f, 24.0f, t));
    const float f = s.cmdFaderDb.exchange (kNoCmd);
    if (f > kNoCmd + 1.0f) setParam ("fader", juce::jlimit (kFaderMin, kFaderMax, f));
    const int m = s.cmdMute.exchange (-1);
    if (m >= 0) setParam ("mute", (float) m);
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
    s.faderDb = fader->load();
    s.trimDb = trim->load();
    s.muted = mute->load() > 0.5f;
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

    applyCommands();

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
    const bool ta = trimAuto->load() > 0.5f;
    if (ta && ! lastTrimAuto) { resetMeasurement(); trimAutoState = 1; }
    if (! ta) trimAutoState = 0;
    lastTrimAuto = ta;
    if (trimAutoState == 1 && analyzeState != kMeasuring && activeSeconds.load() >= 6.0f && slotIndex >= 0)
    {
        publish();
        auto entries = collectEntries();
        entries.erase (std::remove_if (entries.begin(), entries.end(), [this] (auto& e) { return e.id != slotIndex; }), entries.end());
        if (! entries.empty())
        {
            const float t0 = entries[0].trimDb;
            const float t1 = gainStagingTrim (entries[0].activeLufs, network->slot (slotIndex).peakInDb.load());
            Snapshot snap { "Gain staging: " + getInstanceName(), { { slotIndex, network->slot (slotIndex).serial.load(), fader->load(), t0 } } };
            network->pushSnapshot (std::move (snap));
            setParam ("trim", t1);
            setParam ("fader", juce::jlimit (kFaderMin, kFaderMax, fader->load() - (t1 - t0)));   // el nivel de salida no cambia
            lastMessage = "Gain staging listo: trim " + juce::String (t1, 1) + " dB";
        }
        trimAutoState = 2;
    }

    if (analyzeState == kMeasuring)
    {
        analyzeProgress = juce::jmin (1.0f, activeSeconds.load() / kAnalyzeSeconds);
        if (network->analyzeCoordinator.load() == slotIndex && slotIndex >= 0)
            coordinateAnalyze();
        else if (network->analyzeDoneSerial.load() == seenAnalyzeSerial
                 || nowMs() - network->analyzeStartMs.load() > kAnalyzeTimeoutMs + 5000.0)
            analyzeState = kDone;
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

    auto entries = collectEntries();
    applyBalance (entries, "Analizar: gain staging + balance", true);
    network->analyzeCoordinator = -1;
    network->analyzeDoneSerial = seenAnalyzeSerial;
    analyzeState = kDone;
}

void SateliteProcessor::applyBalance (std::vector<BalanceEntry>& entries, const juce::String& label, bool withGainStaging)
{
    Snapshot snap { label, {} };
    std::vector<float> newTrims;
    int changed = 0;
    for (auto& e : entries)
    {
        snap.entries.push_back ({ e.id, network->slot (e.id).serial.load(), e.faderDb, e.trimDb });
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
    bs.strength = strength->load() / 100.0f;
    computeBalance (entries, bs);

    for (size_t k = 0; k < entries.size(); ++k)
    {
        auto& e = entries[k];
        auto& s = network->slot (e.id);
        const float newFader = juce::jlimit (kFaderMin, kFaderMax, e.newFaderDb);
        if (withGainStaging && std::fabs (newTrims[k] - s.trimDb.load()) > 0.05f) s.cmdTrimDb.store (newTrims[k]);
        if (std::fabs (newFader - s.faderDb.load()) > 0.05f) { s.cmdFaderDb.store (newFader); ++changed; }
    }
    network->pushSnapshot (std::move (snap));
    lastMessage = label + ": " + juce::String (changed) + " faders ajustados";
    applyCommands();
}

void SateliteProcessor::startAnalyze()
{
    if (slotIndex < 0) return;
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
    applyBalance (entries, "Balance automatico", false);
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
