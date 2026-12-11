#pragma once

// Balance automático de niveles entre canales y buses (función pura, sin JUCE, fácil de testear).

#include <algorithm>
#include <cmath>
#include <vector>
#include "Roles.h"

namespace satelite
{
struct BalanceEntry
{
    int id = 0;
    int level = kCanal, type = kOtro, group = kNinguno;
    float activeLufs = -100.0f;   // loudness activo de entrada
    float trimDb = 0.0f, faderDb = 0.0f;
    float newFaderDb = 0.0f;      // resultado
    bool changed = false;
};

struct BalanceSettings
{
    float strength = 0.7f;        // 0 = no toca nada, 1 = lleva todo al objetivo
    float maxStepDb = 6.0f;       // límite de seguridad por pasada
    float minFaderDb = -30.0f, maxFaderDb = 6.0f;
    float minActiveLufs = -60.0f; // por debajo se considera sin señal
};

// Grupo que representa una instancia de bus (-1 si no representa ninguno).
inline int groupOfBus (int type)
{
    switch (type)
    {
        case kDrums: case kDrumsKick: return kGDrums;
        case kBajo:                   return kGBajo;
        case kLead: case kSynth:      return kGSynths;
        case kPad: case kFx:          return kGPadsFx;
        case kVoz:                    return kGVoz;
        default:                      return -1;
    }
}

// Conjunto 0: buses y canales que van directo al master. Conjuntos 1..: canales de cada grupo.
// Si el grupo no tiene su bus con SATELITE, sus canales se comparan con todo lo demás.
inline int balanceSetOf (const BalanceEntry& e, const std::vector<BalanceEntry>& all)
{
    if (e.type == kMixBus) return -1;
    if (e.level == kBus || e.group == kNinguno) return 0;
    for (auto& o : all)
        if (o.level == kBus && groupOfBus (o.type) == e.group)
            return e.group;
    return 0;
}

inline float targetRelLu (int type) { return kTypes[(size_t) std::clamp (type, 0, kNumTypes - 1)].relLu; }

inline void computeBalance (std::vector<BalanceEntry>& entries, const BalanceSettings& s)
{
    for (auto& e : entries) { e.newFaderDb = e.faderDb; e.changed = false; }

    for (int set = 0; set < kNumGroups; ++set)
    {
        std::vector<BalanceEntry*> members;
        for (auto& e : entries)
            if (balanceSetOf (e, entries) == set && e.activeLufs > s.minActiveLufs)
                members.push_back (&e);
        if (members.size() < 2)
            continue;

        // ancla = mediana de (nivel actual - objetivo relativo): conserva el nivel general
        std::vector<float> offs;
        for (auto* m : members)
            offs.push_back (m->activeLufs + m->trimDb + m->faderDb - targetRelLu (m->type));
        std::sort (offs.begin(), offs.end());
        const size_t n = offs.size();
        float anchor = n % 2 ? offs[n / 2] : 0.5f * (offs[n / 2 - 1] + offs[n / 2]);

        // si algún fader se pasaría del máximo, baja todo el conjunto (se conserva el balance relativo)
        float excess = 0.0f;
        for (auto* m : members)
        {
            const float post = m->activeLufs + m->trimDb + m->faderDb;
            const float want = m->faderDb + s.strength * (anchor + targetRelLu (m->type) - post);
            excess = std::max (excess, want - s.maxFaderDb);
        }
        if (s.strength > 0.0f) anchor -= excess / s.strength;

        for (auto* m : members)
        {
            const float post = m->activeLufs + m->trimDb + m->faderDb;
            const float desired = anchor + targetRelLu (m->type);
            const float delta = std::clamp (s.strength * (desired - post), -s.maxStepDb, s.maxStepDb);
            const float lo = std::min (s.minFaderDb, m->faderDb), hi = std::max (s.maxFaderDb, m->faderDb);
            m->newFaderDb = std::clamp (m->faderDb + delta, lo, hi);
            m->changed = std::fabs (m->newFaderDb - m->faderDb) > 0.05f;
        }
    }
}

// Gain staging: trim para llevar la entrada a -18 LUFS activos sin que el pico pase -6 dBFS.
inline float gainStagingTrim (float activeLufs, float peakDb, float targetLufs = -18.0f, float peakCeilDb = -6.0f, float limitDb = 24.0f)
{
    if (activeLufs <= -70.0f) return 0.0f;
    float g = targetLufs - activeLufs;
    if (peakDb > -100.0f) g = std::min (g, peakCeilDb - peakDb);
    return std::clamp (g, -limitDb, limitDb);
}
} // namespace satelite
