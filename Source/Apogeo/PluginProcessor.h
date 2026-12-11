#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include "../Common/LoudnessMeter.h"
#include "../Common/PeakMeters.h"
#include "../Common/InputStage.h"
#include "../Common/Limiter.h"
#include "../Common/EqEngine.h"
#include "../Common/ResonanceSuppressor.h"
#include "../Common/Dynamics.h"
#include "../Common/Saturation.h"
#include "../Common/Stereo.h"
#include "../Common/Analyzer.h"
#include "../Common/Output.h"
#include "../Copiloto/Copiloto.h"
#include "../Copiloto/ApvtsCatalog.h"

namespace apogeo
{
struct Target
{
    const char* name;
    float lufs;
};

// Objetivos de loudness integrado. Techo de true peak: parámetro aparte (por defecto -1 dBTP).
inline const std::array<Target, 10> kTargets { {
    { "Club / Psytrance (-7 LUFS)", -7.0f },
    { "Club fuerte (-6 LUFS)", -6.0f },
    { "Club suave (-8 LUFS)", -8.0f },
    { "Streaming general (-14 LUFS)", -14.0f },
    { "Spotify (-14 LUFS)", -14.0f },
    { "Apple Music (-16 LUFS)", -16.0f },
    { "YouTube (-14 LUFS)", -14.0f },
    { "SoundCloud (-9 LUFS)", -9.0f },
    { "Beatport (-8 LUFS)", -8.0f },
    { "Igual a la referencia", -9.0f },   // usa el loudness del tema de referencia cargado
} };

constexpr int kScopeFifoSize = 1 << 15;
} // namespace apogeo

//==============================================================================
class ApogeoProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    ApogeoProcessor();
    ~ApogeoProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "APOGEO.BYMATOO"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    //==============================================================================
    juce::UndoManager undoManager { 3000, 60 };   // historial de deshacer (antes que apvts)
    juce::AudioProcessorValueTreeState apvts;

    // Medición de entrada (antes de procesar)
    orbita::LoudnessMeter inLoudness;
    orbita::TruePeakMeter inTruePeak;
    std::atomic<float> autoGainDb { 0.0f };   // última sugerencia del gain staging automático

    // Medición de salida (se lee desde la interfaz)
    orbita::LoudnessMeter loudness;
    orbita::TruePeakMeter truePeak;
    orbita::CorrelationMeter correlation;
    std::array<std::atomic<float>, 2> blockPeak {};   // máximo desde la última lectura de la UI
    std::array<std::atomic<float>, 2> dcOffset {};
    std::atomic<double> currentSampleRate { 48000.0 };
    std::atomic<double> hostBpm { 0.0 };

    // Limitador (se lee desde la interfaz)
    std::atomic<float> grForUi { 0.0f };       // reducción máxima desde la última lectura de la UI (dB)
    std::atomic<float> grRecentDb { 0.0f };    // máximo de los últimos ~3 s (dB)
    std::atomic<float> clipGrForUi { 0.0f };   // clipper: reducción máxima desde la última lectura de la UI (dB)
    std::atomic<float> clipRecentDb { 0.0f };  // clipper: máximo de los últimos ~3 s (dB)

    // Límites de distorsión: el auto loudness no sube más allá de "suave" y baja si se pasa de "máximo";
    // un cambio de COPILOTO que los pase se deshace solo.
    static constexpr float kLimiterSoftDb = 3.0f, kLimiterMaxDb = 4.0f;
    static constexpr float kClipSoftDb = 1.5f, kClipMaxDb = 2.5f;
    static constexpr float kStagingPeakDb = -6.0f;   // la entrada se lleva a picos de -6 dBTP antes de procesar
    static constexpr float kMaxAutoSatDrive = 2.5f;  // saturación del ANALIZAR: color suave, no volumen
    bool distortionRisk() const { return grRecentDb.load() > kLimiterSoftDb || clipRecentDb.load() > kClipSoftDb; }
    juce::String meterSummary() const;   // "-7.1 LUFS · TP -1.0 dBTP · limitador 2.3 dB · clipper 0.4 dB"

    // EQ y supresor (se leen desde la interfaz)
    orbita::EqEngine eq;
    orbita::ResonanceSuppressor suppressor;
    orbita::DynamicsEngine dynamics;
    orbita::StereoImager stereo;
    void readDynamics (orbita::DynamicsSettings& out) const;
    void readBands (std::array<orbita::BandSettings, orbita::EqEngine::kBands>& out) const;
    static juce::String bandParam (int band, const char* name) { return "b" + juce::String (band + 1) + "_" + name; }
    std::atomic<int> latencySamples { 0 };
    std::atomic<int> loudAutoState { 0 };      // 0 apagado, 1 midiendo, 2 ajustando, 3 en objetivo, 4 frenado para no aplastar

    void requestMeterReset() { resetRequested.store (true); }
    float getTargetLufs() const;
    float getCeilingDb() const { return ceilingParam->load(); }

    // Señal para el espectro y el goniómetro (un solo lector: la UI)
    int popScope (float* l, float* r, int maxSamples);

    // Análisis automático: "Analizar y masterizar" (todo en el hilo de mensajes salvo analyzer.push)
    orbita::TrackAnalyzer analyzer;
    enum class AnalysisState { idle, listening, done };
    AnalysisState analysisState = AnalysisState::idle;
    orbita::TrackAnalyzer::Result analysis;
    juce::StringArray problems;
    double analysisSeconds = 0.0;
    static constexpr double kAnalysisNeeded = 20.0, kAnalysisMinimum = 8.0;
    void startAnalysis();
    void finishAnalysis();      // aplica con lo escuchado hasta ahora (>= kAnalysisMinimum)
    void undoAnalysis();
    bool canUndoAnalysis() const { return preAnalysis.isValid(); }
    int getStyle() const;

    // Referencia: tema comercial para comparar e igualar
    struct ReferenceTrack
    {
        juce::String name;
        double sampleRate = 44100.0;
        std::vector<juce::int16> l, r;
        float lufs = -100.0f, lra = 0.0f, truePeak = -100.0f, sideRatio = 0.0f;
        std::array<float, orbita::kThirdBands> spectrum {};
        int length() const { return (int) l.size(); }
    };
    static std::unique_ptr<ReferenceTrack> analyseReference (const juce::AudioBuffer<float>& audio, double sampleRate, const juce::String& name);
    void loadReferenceFile (const juce::File& f);           // decodifica y analiza en otro hilo
    void installReference (std::unique_ptr<ReferenceTrack> r);
    const ReferenceTrack* getReference() const { return reference.get(); }
    std::atomic<bool> refListen { false }, refLoading { false };
    juce::String refError;
    std::atomic<float> refGainDb { 0.0f };
    bool matchTone();
    bool matchWidth();
    bool matchDynamics();
    void matchLoudness();
    void matchAll();

    // Monitoreo y salida
    orbita::TruePeakMeter codecPeak;                 // true peak después del códec simulado
    std::atomic<float> bypassGainDb { 0.0f };
    bool isMonitoring() const;                        // algo de monitoreo activo (no exportar así)
    juce::String monitoringDescription() const;

    // COPILOTO (Etapa 3): chat con Claude que decide parámetros. Hilo de mensajes; nunca toca el audio.
    orbita::copiloto::Engine& getCopiloto();
    juce::String copilotoContext() const;
    std::vector<orbita::copiloto::ParamInfo> copilotoCatalog();

    // Para los tests: reloj simulado (tiempo de audio) y el temporizador a mano
    std::function<double()> clockForTest;
    void tickForTest() { timerCallback(); }
    void stopTimerForTest() { stopTimer(); }

private:
    double nowMs() const { return clockForTest ? clockForTest() : juce::Time::getMillisecondCounterHiRes(); }

    // Vigilancia después de un cambio de COPILOTO: mide unos segundos de audio, informa en el chat
    // y deshace el cambio si deja al limitador o al clipper por encima de los límites.
    struct Watch
    {
        bool active = false;
        int lineId = 0;
        double since = 0.0, measuredMs = 0.0, lastTick = 0.0;
        int lastBlocks = 0;
        float maxLim = 0.0f, maxClip = 0.0f, baseLim = 0.0f, baseClip = 0.0f;
    } watch;
    void watchStep();
    void startWatch (int lineId);
    juce::String stagedBeforeCopiloto;   // gain staging que se hizo junto con el último cambio de COPILOTO
    std::unique_ptr<orbita::copiloto::Engine> copiloto;
    orbita::copiloto::ParamHistory copilotoHistory;
    orbita::Monitor monitor;
    orbita::Dither dither;
    static constexpr int kRing = 1 << 17;
    juce::AudioBuffer<float> bypassRing, deltaRing, deltaOut;
    int bypassPos = 0, deltaPos = 0;
    bool deltaValid = false;
    std::atomic<bool> dspResetRequested { false };
    juce::LinearSmoothedValue<float> bypassGain;
    void runStage (int stage, juce::AudioBuffer<float>& buffer, int numCh);
    int stageLatency (int stage) const;
    void deltaBegin (const juce::AudioBuffer<float>& buffer, int numCh);
    void deltaEnd (const juce::AudioBuffer<float>& buffer, int numCh, int latency);
    void renderMonitoring (juce::AudioBuffer<float>& buffer, int numCh);
    void resetDsp();
    std::unique_ptr<ReferenceTrack> reference;                // dueño (hilo de mensajes)
    std::atomic<ReferenceTrack*> refAudio { nullptr };        // lo que lee el hilo de audio
    std::vector<std::unique_ptr<ReferenceTrack>> retired;
    std::atomic<int> blockCounter { 0 };
    int retiredAtBlock = 0;
    double retiredAtMs = 0.0;
    juce::LinearSmoothedValue<float> refMix;
    juce::int64 refPos = 0;
    juce::ThreadPool loader { 1 };
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    void referenceTimer();
    void renderReference (juce::AudioBuffer<float>& buffer, int numCh, juce::int64 hostPos, bool playing);
    juce::ValueTree preAnalysis;
    float inMaxShortTerm = -100.0f;   // corto plazo máximo de la entrada durante el análisis (drops)
  public:
    float stagedPeakDb = -100.0f;     // picos de entrada después del gain staging del último ANALIZAR (dBTP)
  private:
    void analysisStep();
    void detectProblems();
    void applyMaster();
    void setParam (const juce::String& id, float value);
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    std::atomic<float>* targetParam = nullptr;
    std::atomic<float>* ceilingParam = nullptr;

    void timerCallback() override;
    void updateInputStage();
    orbita::InputStage inputStage;
    std::atomic<float> *inGain = nullptr, *inAuto = nullptr, *dcOn = nullptr, *subOn = nullptr, *subFreq = nullptr,
                       *subSlope = nullptr, *polL = nullptr, *polR = nullptr, *balance = nullptr;
    std::atomic<bool> inResetRequested { false };
    bool lastAuto = false;
    double autoSince = 0.0;
    std::atomic<bool> resetRequested { false };

    // Loudness final (clipper + limitador true peak, sobremuestreo x4)
    void processLoudness (juce::AudioBuffer<float>&, int numCh);
    void autoLoudnessStep();
    std::unique_ptr<juce::dsp::Oversampling<float>> oversampler;
    // saturación: x4 propio, dry retrasado lo mismo para prender/apagar sin clicks
    std::unique_ptr<juce::dsp::Oversampling<float>> satOs;
    orbita::Saturator saturator;
    orbita::SubHarmonic subHarmonic;
    juce::AudioBuffer<float> satWet, satDelay, satUpDry;
    int satLatency = 0, satDelayPos = 0;
    juce::LinearSmoothedValue<float> satOnSmooth;
    juce::LinearSmoothedValue<float> stOnSmooth;   // estéreo: fundido al prender/apagar
    juce::AudioBuffer<float> stDry;
    juce::AudioBuffer<float> loudDryRing;   // entrada del LOUDNESS, para pasarla limpia cuando está apagado
    int loudDryPos = 0;
    juce::LinearSmoothedValue<float> loudMix;
    bool stereoIdle = false;
    void processSaturation (juce::AudioBuffer<float>&, int numCh);
    orbita::LookaheadLimiter limiter;
    orbita::TruePeakStage tpStage;

    // EQ (fase mínima con SVF o fase lineal con FIR) y supresor de resonancias
    void processEq (juce::AudioBuffer<float>&, int numCh);
    void updateLinearPhase();          // hilo de mensajes
    int computeLatency() const;
    juce::dsp::Convolution linearFir;
    int firSize = 8192;
    std::atomic<bool> linearActive { false };
    juce::String lastFirKey;
    juce::AudioBuffer<float> sideScratch;
    std::atomic<float> *eqOn = nullptr, *eqPhase = nullptr, *resOn = nullptr, *resDepth = nullptr, *resThr = nullptr;
    std::array<std::array<std::atomic<float>*, 7>, orbita::EqEngine::kBands> bandParams {};
    int maxBlock = 512, lookaheadBase = 72;
    double driveGain = 1.0;
    std::atomic<float> *loudOn = nullptr, *drive = nullptr, *clipOn = nullptr, *clipMode = nullptr, *clipThr = nullptr,
                       *release = nullptr, *loudAuto = nullptr;
    std::atomic<float> grForTimer { 0.0f }, clipGrForTimer { 0.0f };
    float clipHoldTimer = 0.0f;
    std::atomic<bool> outResetRequested { false };
    bool lastLoudAuto = false;
    double loudAutoSince = 0.0, lastLoudAdjust = 0.0;
    float loudMaxShortTerm = -100.0f, grHoldTimer = 0.0f;
    std::atomic<bool> loudAutoRestart { false };            // el ANALIZAR pide empezar de cero (esperar 3,5 s)
    std::array<float, 12> limWindow {}, clipWindow {};      // reducción por tick, últimos 3 s
    int winPos = 0;
    std::array<float, 6> stTrail {};   // corto plazo de los últimos 1,5 s (para no subir mientras vuelve de un break)
    int stPos = 0;
    float cleanDriveCap = 18.0f;                            // empuje máximo que se probó limpio
    std::vector<std::pair<double, float>> driveHistory;     // (ms, cambio) de los últimos 3 s, para predecir el corto plazo

    juce::AbstractFifo scopeFifo { apogeo::kScopeFifoSize };
    std::vector<float> scopeL, scopeR;

    std::array<double, 2> dcState {};
    double dcCoef = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ApogeoProcessor)
};
