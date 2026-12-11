#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include "Core/LoudnessMeter.h"
#include "Core/PeakMeters.h"
#include "Network.h"
#include "Balance.h"
#include "Modules/ModuleBase.h"
#include "Modules/CleanModule.h"
#include "Modules/EqModule.h"
#include "Modules/DynModule.h"
#include "Modules/ColorModule.h"
#include "Modules/StereoModule.h"
#include "Modules/SpaceModule.h"
#include "Modules/MixModule.h"
#include "Assistant.h"
#include "Modules/LowModule.h"
#include "../Common/Copiloto/Copiloto.h"
#include "../Common/Copiloto/ApvtsCatalog.h"
#include <map>

//==============================================================================
class SateliteProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    SateliteProcessor();
    ~SateliteProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "SATELITE.BYMATOO"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    // cola de la reverb (decay máximo) más el delay: Ableton la usa al congelar y exportar
    double getTailLengthSeconds() const override { return 12.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;
    void updateTrackProperties (const TrackProperties& properties) override;

    //==============================================================================
    juce::AudioProcessorValueTreeState apvts;
    juce::SharedResourcePointer<satelite::Network> network;
    int getSlot() const { return slotIndex; }

    // Identidad (hilo de mensajes)
    juce::String getInstanceName() const;
    void setInstanceName (const juce::String& n, bool userEdited);
    int getLevel() const { return apvts.state.getProperty ("level", (int) satelite::kCanal); }
    int getType() const  { return apvts.state.getProperty ("type", (int) satelite::kOtro); }
    int getGroup() const { return apvts.state.getProperty ("group", (int) satelite::kNinguno); }
    void setLevel (int v) { apvts.state.setProperty ("level", v, nullptr); }
    void setType (int v)  { apvts.state.setProperty ("type", v, nullptr); apvts.state.setProperty ("typeSet", true, nullptr); }
    void setGroup (int v) { apvts.state.setProperty ("group", v, nullptr); }
    juce::Colour getTrackColour() const { return juce::Colour ((juce::uint32) (juce::int64) apvts.state.getProperty ("colour", (juce::int64) 0xff3ee6cf)); }

    // Parámetros (hilo de mensajes; notifica al host: Ableton lo ve, lo graba y lo deshace)
    float getParam (const juce::String& id) const { return apvts.getRawParameterValue (id)->load(); }
    void setParam (const juce::String& id, float value);

    // Control de cualquier instancia de la Red (la propia o una remota)
    void setParamOf (int slot, const juce::String& id, float value);
    void setFaderOf (int slot, float db) { setParamOf (slot, "fader", db); }
    void setMuteOf (int slot, bool m)    { setParamOf (slot, "mute", m ? 1.0f : 0.0f); }

    // Automático
    enum AutoModule { kAutoClean = 1 << 0, kAutoEq = 1 << 1, kAutoDyn = 1 << 2, kAutoLow = 1 << 3, kAutoColor = 1 << 4, kAutoStereo = 1 << 5, kAutoSpace = 1 << 6, kAutoMix = 1 << 7, kAutoRef = 1 << 8, kAutoAll = 0xffff };
    void startAnalyze();                                   // todas las instancias: medir y ajustar todo
    void balanceNow();                                     // balance con lo medido hasta ahora
    void runAuto (int modules, const juce::String& label, juce::uint32 group = 0);   // esta instancia
    juce::String undoLast() { return network->undo(); }
    satelite::AutoContext makeAutoContext() const;

    enum AnalyzeState { kIdle = 0, kMeasuring, kDone };
    std::atomic<int> analyzeState { kIdle };
    std::atomic<float> analyzeProgress { 0.0f };
    std::atomic<int> trimAutoState { 0 };   // 0 apagado, 1 midiendo, 2 fijado
    juce::String lastMessage;               // hilo de mensajes

    // Medición (se lee desde la interfaz)
    satk::LoudnessMeter inLoudness, outLoudness;
    std::atomic<float> inPeakMax { 0.0f };          // lineal, desde el último análisis
    std::atomic<float> activeSeconds { 0.0f };
    std::array<std::atomic<float>, 2> outMeterDb { { -100.0f, -100.0f } };   // con caída de 20 dB/s
    std::array<std::atomic<float>, 2> outPeakHoldDb { { -100.0f, -100.0f } };
    std::atomic<float> outClip { 0.0f };
    satelite::dsp::Analyzer analyzer;               // espectro de entrada (después del trim)
    double getSampleRateSafe() const { return sr; }
    std::atomic<double> hostBpm { 0.0 }, hostPpq { 0.0 };
    satelite::HostInfo testHost;   // los tests pueden simular el transporte
    bool useTestHost = false;
    std::atomic<bool> hostPlaying { false };

    // Módulos
    satelite::CleanModule clean;
    satelite::EqModule eq;
    satelite::DynModule dyn;
    satelite::ColorModule color;
    satelite::StereoModule stereo;
    satelite::SpaceModule space;
    satelite::MixModule mix;
    satelite::dsp::Analyzer refAnalyzer;   // referencia (entra por el sidechain)

    // Referencia: diferencia de tono (dB) entre la referencia y esta salida, en 9 bandas de octava
    static constexpr int kRefBands = 9;
    static double refBandLo (int b) { return 31.25 * std::pow (2.0, b); }
    bool referenceDiff (std::array<float, kRefBands>& diff) const;
    satelite::Changes referenceMatch() const;

    // Pedidos en texto ("bajá un poco el hat", "subí el lead en el drop"): aplica y devuelve la respuesta
    juce::String runCommand (const juce::String& text);
    satelite::PRef refOn;
    int sectionCandidate = 0, sectionTicks = 0;
    satelite::LowModule low;

    // Respuesta total de la cadena (para dibujar y estimar el espectro de salida)
    double chainMagnitude (double hz) const { return clean.magnitude (hz) * eq.magnitude (hz); }

    void tick();   // trabajo del hilo de mensajes (lo llama el timer; público para los tests)

    // COPILOTO (Etapa 3, opcional): chat con Claude que ve toda la Red y decide parámetros de cualquier
    // instancia. Se crea recién cuando se abre la pestaña; sin API key no hace nada.
    orbita::copiloto::Engine& getCopiloto();
    juce::String copilotoContext() const;
    std::vector<orbita::copiloto::ParamInfo> copilotoCatalog();
    static bool copilotoAllows (const juce::String& id);

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void timerCallback() override { tick(); }
    void publish();
    void applyCommands();
    void resetMeasurement();
    void coordinateAnalyze();
    void applyChanges (const satelite::Changes& changes);
    std::vector<satelite::BalanceEntry> collectEntries();
    void applyBalance (std::vector<satelite::BalanceEntry>& entries, const juce::String& label, bool withGainStaging, juce::uint32 group);

    int slotIndex = -1;
    satelite::PRef trim, trimAuto, pol, fader, mute, strength;

    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> inGain, outGain;
    double sr = 48000.0, activeHold = 0.0;
    std::atomic<bool> resetRequested { false };
    juce::uint32 seenAnalyzeSerial = 0;
    bool lastTrimAuto = false;
    double holdTimerMs[2] {};
    int publishCounter = 0;
    float trimAtMeasure = 0.0f;
    std::atomic<int> cachedType { satelite::kOtro };

    juce::SpinLock trackLock;
    juce::String pendingTrackName;
    juce::uint32 pendingTrackColour = 0;
    bool trackDirty = false;

    std::map<juce::String, std::pair<int, juce::uint32>> copilotoTargets;   // instancia -> (lugar, serie)
    juce::String slotLabel (int slot) const;
    void publishParams();
    int paramPublishCounter = 0;
    std::unique_ptr<orbita::copiloto::Engine> copiloto;   // último: se destruye primero

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SateliteProcessor)
};
