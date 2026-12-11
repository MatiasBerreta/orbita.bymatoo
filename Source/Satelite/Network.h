#pragma once

// La Red: memoria compartida por todas las instancias de SATELITE dentro del proceso de Ableton.
// Lugares fijos con valores atómicos: el hilo de audio nunca espera ni pide memoria.

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>
#include "Roles.h"

namespace satelite
{
constexpr int kMaxSlots = 64;
constexpr int kBands = 32;           // bandas de espectro (tercios de octava aprox., 25 Hz .. 20 kHz)
constexpr float kNoCmd = -1000.0f;   // "sin orden pendiente"

// Origen de cada cambio de parámetro: así el plugin nunca confunde sus propios cambios con los del productor.
enum Origin : int { kOrigUser = 0, kOrigAi, kOrigAuto, kOrigHost, kOrigUndo, kOrigPeak };
inline const char* originName (int o)
{
    switch (o)
    {
        case kOrigUser: return "productor";
        case kOrigAi:   return "IA";
        case kOrigAuto: return "automatico";
        case kOrigHost: return "Ableton (carga)";
        case kOrigUndo: return "deshacer";
        case kOrigPeak: return "ajuste de picos";
        default:        return "?";
    }
}

// Orden para una instancia: parámetro, valor y quién la manda
struct Cmd { juce::String id; float value = 0.0f; int origin = kOrigAuto; };

inline float bandCentreHz (int b) { return 25.0f * std::pow (2.0f, (float) b * (std::log2 (20000.0f / 25.0f) / (float) (kBands - 1))); }

struct Slot
{
    std::atomic<bool> used { false };
    std::atomic<juce::uint32> serial { 0 };          // cambia cada vez que el lugar se reasigna
    std::atomic<juce::uint32> uid { 0 };             // ID estable de la instancia (se guarda en el proyecto)

    // identidad (el nombre solo se toca desde el hilo de mensajes)
    std::atomic<int> level { kCanal }, type { kOtro }, group { kNinguno };
    std::atomic<juce::uint32> colour { 0xff3ee6cf };

    // medición
    std::atomic<float> activeLufs { -100.0f };   // loudness activo de entrada (integrado con gating)
    std::atomic<float> shortTermOut { -100.0f }; // corto plazo a la salida
    std::atomic<float> peakInDb { -100.0f };     // pico máximo de entrada desde el último análisis
    std::atomic<float> meterDb { -100.0f };      // medidor de salida con caída (para las tiras remotas)
    std::atomic<float> activeSeconds { 0.0f };   // segundos con señal desde el último análisis
    std::array<std::atomic<float>, kBands> spectrum {};       // dB por banda, promedio largo (salida estimada)
    std::array<std::atomic<float>, kBands> liveSpectrum {};   // dB por banda, en vivo (~300 ms)
    std::atomic<double> lastAudioMs { 0.0 };     // último bloque de audio procesado
    std::atomic<long long> samplesDone { 0 };    // muestras procesadas (reloj de audio, para verificar cambios)
    std::atomic<float> gainDb { -100.0f };       // ganancia del canal ahora: corto plazo de salida - corto plazo de entrada
    std::atomic<float> outPeakDb { -100.0f };    // pico de salida reciente (retención 1,5 s)
    std::atomic<int> section { 0 };              // sección que suena (MixModule::kSec...)
    std::atomic<int> measuredSection { 0 };      // sección donde se midió el último análisis

    // parámetros publicados
    std::atomic<float> faderDb { 0.0f }, trimDb { 0.0f };
    std::atomic<bool> muted { false };
    std::atomic<float> secDropDb { 0.0f }, secBreakDb { 0.0f };
    std::atomic<bool> secOn { false };

    // órdenes de otras instancias: (id de parámetro, valor). La dueña las aplica en su hilo de mensajes.
    std::mutex cmdMutex;
    std::vector<Cmd> cmds;
    std::atomic<int> numCmds { 0 };

    std::array<std::atomic<float>, 12> chroma {};   // perfil de notas (para la tonalidad)

    // valores de todos los parámetros (para COPILOTO; los publica la dueña ~1 vez por segundo)
    std::mutex paramsMutex;
    std::vector<std::pair<juce::String, float>> params;

    juce::String name;   // hilo de mensajes
};

// Groove del kick: lo publica la instancia del kick y lo usan las demás para el ducking predictivo
// (sincronizado al transporte de Ableton, sin retraso).
struct KickGroove
{
    std::atomic<int> owner { -1 };                 // lugar de la instancia del kick
    std::atomic<juce::uint32> pattern { 0 };       // 16 pasos (semicorcheas) de un compás de 4/4
    std::atomic<float> offsetPpq { 0.0f };         // corrimiento del golpe dentro del paso (negras)
    std::atomic<float> decayMs { 120.0f };         // del golpe a -12 dB
    std::atomic<float> fundamentalHz { 0.0f };     // nota del kick
    std::atomic<float> liveEnv { 0.0f };           // envolvente en vivo 0..1 (respaldo sin transporte)

    // graves del kick (mono, <150 Hz) indexados por la posición de Ableton en muestras
    static constexpr int kRing = 1 << 15;
    std::array<float, kRing> ring {};
    std::atomic<long long> ringLastPos { -1 };
};

// Foto de los parámetros tocados por un cambio automático, para deshacerlo.
struct Snapshot
{
    juce::String label;
    juce::uint32 group = 0;   // las fotos con el mismo grupo (≠ 0) se deshacen juntas
    struct Entry { int slot; juce::uint32 serial; std::vector<std::pair<juce::String, float>> values; };
    std::vector<Entry> entries;
};

class Network
{
public:
    Network() = default;

    int claim()
    {
        std::lock_guard<std::mutex> lk (claimMutex);
        for (int i = 0; i < kMaxSlots; ++i)
        {
            auto& s = slots[(size_t) i];
            if (! s.used.load())
            {
                s.serial.fetch_add (1);
                s.activeLufs = -100.0f; s.shortTermOut = -100.0f; s.peakInDb = -100.0f; s.meterDb = -100.0f;
                s.activeSeconds = 0.0f; s.faderDb = 0.0f; s.trimDb = 0.0f; s.muted = false;
                s.uid = 0; s.samplesDone = 0; s.gainDb = -100.0f; s.outPeakDb = -100.0f; s.section = 0; s.measuredSection = 0;
                { std::lock_guard<std::mutex> cl (s.cmdMutex); s.cmds.clear(); s.numCmds = 0; }
                { std::lock_guard<std::mutex> pl (s.paramsMutex); s.params.clear(); }
                for (auto& b : s.spectrum) b.store (-100.0f);
                for (auto& b : s.liveSpectrum) b.store (-100.0f);
                for (auto& c : s.chroma) c.store (0.0f);
                s.lastAudioMs = 0.0;
                s.used.store (true);
                return i;
            }
        }
        return -1;   // red llena: la instancia funciona sola
    }

    void release (int i)
    {
        if (i < 0) return;
        std::lock_guard<std::mutex> lk (claimMutex);
        slots[(size_t) i].used.store (false);
        slots[(size_t) i].serial.fetch_add (1);
        int mainMe = i;
        if (mainSlot.compare_exchange_strong (mainMe, -1)) { masterPeakDb = -100.0f; masterCoverage = 0.0f; peakBusy = 0; }
        int me = i;
        if (groove.owner.compare_exchange_strong (me, -1)) { groove.pattern = 0; groove.ringLastPos = -1; }
    }

    Slot& slot (int i) { return slots[(size_t) i]; }

    std::vector<int> usedSlots() const
    {
        std::vector<int> v;
        for (int i = 0; i < kMaxSlots; ++i)
            if (slots[(size_t) i].used.load()) v.push_back (i);
        return v;
    }

    // Busca una instancia por nombre (sin mayúsculas, coincidencia parcial). -1 si no hay.
    // Lugar de la instancia con ese ID estable (-1 si no está abierta)
    int findByUid (juce::uint32 uid) const
    {
        if (uid == 0) return -1;
        for (int i = 0; i < kMaxSlots; ++i)
            if (slots[(size_t) i].used.load() && slots[(size_t) i].uid.load() == uid) return i;
        return -1;
    }

    bool uidInUse (juce::uint32 uid, int exceptSlot) const
    {
        for (int i = 0; i < kMaxSlots; ++i)
            if (i != exceptSlot && slots[(size_t) i].used.load() && slots[(size_t) i].uid.load() == uid) return true;
        return false;
    }

    int findByName (const juce::String& query) const
    {
        const auto q = query.trim().toLowerCase();
        int partial = -1;
        for (int i = 0; i < kMaxSlots; ++i)
        {
            const auto& s = slots[(size_t) i];
            if (! s.used.load()) continue;
            const auto n = s.name.toLowerCase();
            if (n == q) return i;
            if (partial < 0 && q.isNotEmpty() && n.contains (q)) partial = i;
        }
        return partial;
    }

    // ---------------------------------------------------------------- órdenes
    void send (int i, const juce::String& paramId, float value, int origin)
    {
        if (i < 0 || i >= kMaxSlots) return;
        auto& s = slots[(size_t) i];
        std::lock_guard<std::mutex> lk (s.cmdMutex);
        for (auto& c : s.cmds)
            if (c.id == paramId) { c.value = value; c.origin = origin; return; }
        s.cmds.push_back ({ paramId, value, origin });
        s.numCmds = (int) s.cmds.size();
    }

    std::vector<Cmd> takeCommands (int i)
    {
        auto& s = slots[(size_t) i];
        std::vector<Cmd> v;
        if (s.numCmds.load() == 0) return v;
        std::lock_guard<std::mutex> lk (s.cmdMutex);
        v.swap (s.cmds);
        s.numCmds = 0;
        return v;
    }

    // ---------------------------------------------------------------- análisis global
    // Una instancia pide "Analizar": todas reinician su medición y aprenden. La coordinadora
    // espera a que todas tengan suficiente señal y después calcula el balance.
    std::atomic<juce::uint32> analyzeSerial { 0 };
    std::atomic<int> analyzeCoordinator { -1 };
    std::atomic<double> analyzeStartMs { 0.0 };
    std::atomic<juce::uint32> analyzeDoneSerial { 0 };

    KickGroove groove;

    // ---------------------------------------------------------------- master (instancia Main)
    // La instancia Main mide el pico del master en todo el tema y, cuando se le pide, mueve todos los faders
    // de salida la misma cantidad de dB para que ese pico quede en -6 dBFS (el balance no cambia).
    std::atomic<int> mainSlot { -1 };
    std::atomic<float> masterPeakDb { -100.0f };      // pico máximo del tema completo (con la mezcla actual)
    std::atomic<float> masterCoverage { 0.0f };       // parte del tema medida con la mezcla actual (0..1)
    std::atomic<float> masterSongSeconds { 0.0f };    // largo del tema medido
    std::atomic<bool> masterEstimated { false };      // parte del pico es estimado (falta volver a escuchar)
    std::atomic<int> peakBusy { 0 };                  // 1 esperando audio, 2 verificando
    std::atomic<juce::uint32> mixSerial { 0 };        // la mezcla cambió (pedido, Analizar): lo medido antes queda viejo

    struct PeakRequest { juce::String reason; juce::uint32 requester = 0, group = 0; };
    void requestPeakAdjust (const juce::String& reason, juce::uint32 requesterUid, juce::uint32 group)
    {
        std::lock_guard<std::mutex> lk (peakMutex);
        if (group != 0 && group == peakRequest.group) return;   // Analizar termina en cada instancia: un solo ajuste
        peakRequest = { reason, requesterUid, group };
        ++peakRequestSerial;
    }
    bool takePeakRequest (juce::uint32& seen, PeakRequest& out)
    {
        std::lock_guard<std::mutex> lk (peakMutex);
        if (seen == peakRequestSerial) return false;
        seen = peakRequestSerial;
        out = peakRequest;
        return true;
    }
    // Resultado de cada ajuste: lo muestra la instancia que lo pidió (en el chat y en la barra de estado)
    void postPeakReport (const juce::String& text, juce::uint32 requesterUid)
    {
        std::lock_guard<std::mutex> lk (peakMutex);
        peakReports.push_back ({ ++peakReportSerial, requesterUid, text });
        if (peakReports.size() > 32) peakReports.erase (peakReports.begin());
    }
    // avisos nuevos para esta instancia (en orden)
    juce::StringArray takePeakReports (juce::uint32& seen, juce::uint32 me)
    {
        std::lock_guard<std::mutex> lk (peakMutex);
        juce::StringArray out;
        for (auto& r : peakReports)
            if (r.serial > seen && r.to == me) out.add (r.text);
        seen = peakReportSerial;
        return out;
    }
    juce::uint32 peakReportSerialNow() { std::lock_guard<std::mutex> lk (peakMutex); return peakReportSerial; }
    juce::uint32 peakRequestSerialNow() { std::lock_guard<std::mutex> lk (peakMutex); return peakRequestSerial; }

    // ---------------------------------------------------------------- historial
    void pushSnapshot (Snapshot s)
    {
        std::lock_guard<std::mutex> lk (historyMutex);
        history.push_back (std::move (s));
        if (history.size() > 30) history.erase (history.begin());
        ++historyVersion;
    }

    // Deshace el último cambio: deja órdenes con los valores anteriores. Devuelve la etiqueta.
    juce::String undo()
    {
        std::vector<Snapshot> undone;
        {
            std::lock_guard<std::mutex> lk (historyMutex);
            if (history.empty()) return {};
            const auto g = history.back().group;
            do
            {
                undone.push_back (std::move (history.back()));
                history.pop_back();
            } while (g != 0 && ! history.empty() && history.back().group == g);
            ++historyVersion;
        }
        // de la más nueva a la más vieja: el último valor enviado es el más antiguo
        for (auto& s : undone)
            for (auto& e : s.entries)
            {
                auto& sl = slots[(size_t) e.slot];
                if (! sl.used.load() || sl.serial.load() != e.serial) continue;
                for (auto& v : e.values) send (e.slot, v.first, v.second, kOrigUndo);
            }
        return undone.back().label;
    }

    // Deshace un pedido completo (todas las fotos de ese grupo), aunque después haya habido otros cambios.
    juce::String undoGroup (juce::uint32 g)
    {
        if (g == 0) return {};
        std::vector<Snapshot> undone;
        {
            std::lock_guard<std::mutex> lk (historyMutex);
            for (int k = (int) history.size() - 1; k >= 0; --k)
                if (history[(size_t) k].group == g)
                {
                    undone.push_back (std::move (history[(size_t) k]));
                    history.erase (history.begin() + k);
                }
            if (undone.empty()) return {};
            ++historyVersion;
        }
        for (auto& s : undone)   // de la más nueva a la más vieja: queda el valor más antiguo
            for (auto& e : s.entries)
            {
                auto& sl = slots[(size_t) e.slot];
                if (! sl.used.load() || sl.serial.load() != e.serial) continue;
                for (auto& v : e.values) send (e.slot, v.first, v.second, kOrigUndo);
            }
        return undone.back().label;
    }

    bool hasGroup (juce::uint32 g)
    {
        std::lock_guard<std::mutex> lk (historyMutex);
        for (auto& s : history) if (s.group == g) return true;
        return false;
    }

    // Grupo nuevo para un pedido (los análisis usan su número de serie, que es chico)
    juce::uint32 newRequestGroup() { return 0x40000000u | (juce::uint32) ((++requestCounter) & 0x3fffffff); }

    std::vector<juce::String> historyLabels()
    {
        std::lock_guard<std::mutex> lk (historyMutex);
        std::vector<juce::String> v;
        for (auto& s : history) v.push_back (s.label);
        return v;
    }

    int getHistoryVersion() const { return historyVersion.load(); }

private:
    std::array<Slot, kMaxSlots> slots;
    std::mutex claimMutex, historyMutex, peakMutex;
    PeakRequest peakRequest;
    juce::uint32 peakRequestSerial = 0, peakReportSerial = 0;
    struct PeakReport { juce::uint32 serial, to; juce::String text; };
    std::vector<PeakReport> peakReports;
    std::vector<Snapshot> history;
    std::atomic<int> historyVersion { 0 };
    std::atomic<int> requestCounter { 0 };
};
} // namespace satelite
