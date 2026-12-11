#pragma once

// Pico del master en TODO el tema (lo mide la instancia Main, en el master de Ableton).
//
// El tema se divide en tramos de 0,1 s según la posición de Ableton; de cada tramo se guarda el pico.
// El pico del tema es el máximo de todos los tramos, se esté escuchando la parte que sea.
// - Cuando todos los faders se mueven X dB juntos (ajuste de picos), cada tramo se corre X dB: es exacto.
// - Cuando la mezcla cambia de otra forma (un pedido, Analizar, una perilla), lo medido queda "viejo":
//   se estima con la diferencia mediana de los tramos que se vuelven a escuchar, hasta que se reescuche todo.
// Función pura (sin audio ni red): fácil de probar.

#include <juce_core/juce_core.h>
#include <algorithm>
#include <map>
#include <vector>

namespace satelite
{
struct MasterPeaks
{
    static constexpr double kSegSeconds = 0.1;
    struct Seg { float peak = -100.0f; bool fresh = false; };
    std::map<long long, Seg> segs;
    std::vector<float> diffs;   // nuevo - viejo, en tramos que se volvieron a escuchar después del cambio

    void clear() { segs.clear(); diffs.clear(); }

    void markStale()
    {
        for (auto& s : segs) s.second.fresh = false;
        diffs.clear();
    }

    void add (long long seg, float peakDb)
    {
        auto it = segs.find (seg);
        if (it == segs.end()) { segs[seg] = { peakDb, true }; return; }
        auto& s = it->second;
        if (s.fresh) { s.peak = peakDb; return; }   // la última pasada: la mezcla como está ahora
        if (s.peak > -90.0f && peakDb > -90.0f) diffs.push_back (peakDb - s.peak);
        s.peak = peakDb;
        s.fresh = true;
    }

    // todos los faders se movieron db juntos: el master se mueve exactamente db en cada tramo
    void shift (float db)
    {
        for (auto& s : segs)
            if (s.second.peak > -99.0f) s.second.peak += db;
    }

    float staleDelta() const
    {
        if (diffs.size() < 10) return 0.0f;
        auto d = diffs;
        std::nth_element (d.begin(), d.begin() + (long) (d.size() / 2), d.end());
        return d[d.size() / 2];
    }

    // pico del tema completo; estimated = algún tramo viejo podría ser el máximo
    float peak (bool* estimated = nullptr) const
    {
        const float delta = staleDelta();
        float best = -100.0f;
        bool est = false;
        for (auto& s : segs)
        {
            if (s.second.peak <= -99.0f) continue;
            const float v = s.second.fresh ? s.second.peak : s.second.peak + delta;
            if (v > best) { best = v; est = ! s.second.fresh; }
        }
        if (estimated != nullptr) *estimated = est;
        return best;
    }

    int freshCount() const { int n = 0; for (auto& s : segs) n += s.second.fresh ? 1 : 0; return n; }
    int staleCount() const { return (int) segs.size() - freshCount(); }
    float coverage() const { return segs.empty() ? 0.0f : (float) freshCount() / (float) segs.size(); }
    float seconds() const { return (float) (segs.size() * kSegSeconds); }

    // para guardar con el proyecto (base64)
    juce::String serialize() const
    {
        juce::MemoryOutputStream os;
        const float delta = staleDelta();   // lo estimado se guarda ya estimado
        os.writeInt ((int) segs.size());
        for (auto& s : segs)
        {
            os.writeInt64 (s.first);
            os.writeFloat (s.second.fresh || s.second.peak <= -99.0f ? s.second.peak : s.second.peak + delta);
            os.writeBool (s.second.fresh);
        }
        return os.getMemoryBlock().toBase64Encoding();
    }

    bool deserialize (const juce::String& b64)
    {
        juce::MemoryBlock mb;
        if (b64.isEmpty() || ! mb.fromBase64Encoding (b64)) return false;
        juce::MemoryInputStream is (mb, false);
        const int n = is.readInt();
        if (n < 0 || n > 200000) return false;
        clear();
        for (int i = 0; i < n && ! is.isExhausted(); ++i)
        {
            const auto k = is.readInt64();
            const float p = is.readFloat();
            const bool f = is.readBool();
            segs[k] = { p, f };
        }
        return true;
    }
};
} // namespace satelite
