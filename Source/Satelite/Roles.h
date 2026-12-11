#pragma once

// Nivel, tipo y grupo de cada instancia, con sus objetivos de balance.

#include <array>
#include <juce_core/juce_core.h>

namespace satelite
{
enum Level { kCanal = 0, kBus = 1 };

enum Type
{
    kKick = 0, kDrumsKick, kDrums, kClapSnare, kHatPerc, kBajo, kLead, kSynth, kPad, kFx, kVoz, kMixBus, kOtro,
    kMain,   // en el master de Ableton: solo mide el pico del master (no procesa el sonido)
    kNumTypes
};

enum Group { kNinguno = 0, kGDrums, kGBajo, kGSynths, kGPadsFx, kGVoz, kNumGroups };

struct TypeInfo
{
    const char* name;
    float relLu;          // nivel objetivo relativo al kick (loudness activo)
    bool lowEnd;          // kick/bajo: sin high-pass automático
};

inline const std::array<TypeInfo, kNumTypes> kTypes { {
    { "Kick",            0.0f,  true },
    { "Drums con kick",  0.5f,  true },
    { "Drums",          -5.0f,  false },
    { "Clap / Snare",   -4.0f,  false },
    { "Hat / Perc",    -10.0f,  false },
    { "Bajo",           -1.5f,  true },
    { "Lead",           -4.0f,  false },
    { "Synth",          -6.0f,  false },
    { "Pad",           -10.0f,  false },
    { "FX",            -11.0f,  false },
    { "Voz",            -2.0f,  false },
    { "Mix Bus",         0.0f,  true },
    { "Otro",           -8.0f,  false },
    { "Main (master)",   0.0f,  true },
} };

inline const std::array<const char*, kNumGroups> kGroups { { "Ninguno (al master)", "Drums", "Bajo", "Synths / Leads", "Pads / FX", "Voz" } };
inline const std::array<const char*, 2> kLevels { { "Canal", "Bus" } };

// Adivina el tipo por el nombre de la pista de Ableton.
inline int guessType (const juce::String& trackName, int fallback = kOtro)
{
    const auto n = trackName.toLowerCase();
    auto has = [&n] (std::initializer_list<const char*> words)
    {
        for (auto* w : words)
            if (n.contains (w)) return true;
        return false;
    };
    if (n.trim() == "main")                                          return kMain;   // la instancia que va en el master de Ableton
    if (has ({ "master", "mix bus", "mixbus", "2bus", "2 bus" }))   return kMixBus;
    if (has ({ "drum", "bateria", "batería", "perc bus" }))          return has ({ "kick", "bd" }) ? kDrumsKick : kDrums;
    if (has ({ "kick", "bombo", "bd " })  || n == "bd")             return kKick;
    if (has ({ "bass", "bajo", "sub", "808" }))                      return kBajo;
    if (has ({ "clap", "snare", "caja", "rim" }))                    return kClapSnare;
    if (has ({ "hat", "hh", "hihat", "ride", "crash", "cymbal", "shaker", "perc", "tom", "conga" })) return kHatPerc;
    if (has ({ "vox", "voz", "vocal", "voice", "acapella", "chant" })) return kVoz;
    if (has ({ "lead", "arp", "pluck", "acid", "303", "melod" }))     return kLead;
    if (has ({ "pad", "atmo", "chord", "string", "drone" }))          return kPad;
    if (has ({ "fx", "riser", "sweep", "impact", "noise", "crash fx", "downlifter", "uplifter" })) return kFx;
    if (has ({ "synth", "stab", "keys", "piano" }))                   return kSynth;
    return fallback;
}

// Prioridad en la mezcla (más alto = manda). El anti-choque corta al de menor prioridad.
inline int priorityOf (int type)
{
    switch (type)
    {
        case kKick: case kDrumsKick: return 10;
        case kBajo:      return 9;
        case kVoz:       return 8;
        case kLead:      return 7;
        case kClapSnare: return 6;
        case kDrums:     return 5;
        case kSynth:     return 4;
        case kHatPerc:   return 3;
        case kPad:       return 2;
        case kFx:        return 1;
        default:         return 0;
    }
}

inline int defaultGroupFor (int type)
{
    switch (type)
    {
        case kKick: case kClapSnare: case kHatPerc: return kGDrums;
        case kBajo:                                  return kGBajo;
        case kLead: case kSynth:                     return kGSynths;
        case kPad: case kFx:                         return kGPadsFx;
        case kVoz:                                   return kGVoz;
        default:                                     return kNinguno;
    }
}
} // namespace satelite
