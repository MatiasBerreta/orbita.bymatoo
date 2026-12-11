#pragma once

// Pedidos en castellano para subir, bajar o mutear cualquier canal o bus de la Red:
//   "bajá un poco el hat", "subí el lead en el drop", "bajá 3 dB el pad en el break", "muteá las voces".
// El destino se busca por el nombre de la pista y, si no aparece, por el tipo (hat, bajo, voz...).
// "en el drop" / "en el break" usa los ajustes por sección; si no, mueve el fader.
// Es una función pura: devuelve las acciones y la respuesta; quien llama las aplica (con deshacer).

#include <juce_core/juce_core.h>
#include <functional>
#include <vector>
#include "Network.h"

namespace satelite::assistant
{
struct Action { int slot; juce::String id; float value; };
struct Result { std::vector<Action> actions; juce::String reply; };

inline juce::String plain (const juce::String& s)
{
    juce::String out;
    const juce::String lower = s.toLowerCase();
    for (auto p = lower.getCharPointer(); ! p.isEmpty(); ++p)
    {
        juce::juce_wchar c = *p;
        switch (c)
        {
            case 0xe1: case 0xe0: case 0xe4: c = 'a'; break;
            case 0xe9: case 0xe8: case 0xeb: c = 'e'; break;
            case 0xed: case 0xec: case 0xef: c = 'i'; break;
            case 0xf3: case 0xf2: case 0xf6: c = 'o'; break;
            case 0xfa: case 0xf9: case 0xfc: c = 'u'; break;
            case 0xf1: c = 'n'; break;
            case 0xbf: case 0xa1: c = ' '; break;   // signos de apertura
            default: break;
        }
        out << juce::String::charToString (c);
    }
    return out;
}

inline int typeForWord (const juce::String& w)
{
    auto any = [&w] (std::initializer_list<const char*> l) { for (auto* k : l) if (w == k) return true; return false; };
    if (any ({ "kick", "kicks", "bombo", "bd" }))                                              return kKick;
    if (any ({ "bajo", "bajos", "bass", "sub", "subs" }))                                       return kBajo;
    if (any ({ "hat", "hats", "hihat", "hihats", "hh", "perc", "percu", "percus", "percusion", "percusiones", "shaker", "ride" })) return kHatPerc;
    if (any ({ "clap", "claps", "snare", "snares", "redoblante", "caja" }))                     return kClapSnare;
    if (any ({ "lead", "leads", "melodia" }))                                                   return kLead;
    if (any ({ "synth", "synths", "sinte", "sintes" }))                                         return kSynth;
    if (any ({ "pad", "pads", "colchon", "colchones" }))                                        return kPad;
    if (any ({ "fx", "efecto", "efectos" }))                                                    return kFx;
    if (any ({ "voz", "voces", "vocal", "vocales", "vox" }))                                    return kVoz;
    if (any ({ "drums", "bateria", "baterias" }))                                               return kDrums;
    return -1;
}

// current (slot, id): valor actual de un parámetro de esa instancia (fader, sec_drop, sec_break)
inline Result parse (const juce::String& text, Network& net, std::function<float (int, const juce::String&)> current)
{
    Result res;
    const juce::String t = plain (text);
    juce::StringArray w;
    w.addTokens (t, " ,;:!?\"'()", "");   // el punto no corta: "3.5 dB"
    for (auto& s : w) s = s.trimCharactersAtEnd (".");
    w.removeEmptyStrings();
    if (w.isEmpty()) { res.reply = "Decime que canal subir o bajar (por ejemplo: bajale un poco al hat)."; return res; }

    // ---- intención
    enum { kNone, kUp, kDown, kMute, kUnmute } what = kNone;
    for (auto& s : w)
    {
        if (what != kNone) break;
        if (s.startsWith ("desmute") || s.startsWith ("desmut") || s.startsWith ("activa") || s.startsWith ("prende")) what = kUnmute;
        else if (s.startsWith ("mute") || s.startsWith ("silenci") || s.startsWith ("calla") || s.startsWith ("apaga")) what = kMute;
        else if ((s.startsWith ("sub") && s != "sub" && s != "subs") || s.startsWith ("levant") || s.startsWith ("aument") || s == "mas") what = kUp;
        else if ((s.startsWith ("baj") && s != "bajo" && s != "bajos") || s == "menos" || s.startsWith ("atenu") || s.startsWith ("reduc")) what = kDown;
    }
    if (what == kNone) { res.reply = "No entendi si subir, bajar o mutear. Proba: \"subi el lead en el drop\"."; return res; }

    // ---- cantidad
    float amount = 2.0f;
    for (int i = 0; i < w.size(); ++i)
    {
        const auto& s = w[i];
        auto num = s.retainCharacters ("0123456789.,").replaceCharacter (',', '.');
        const bool hasDb = s.endsWith ("db") || (i + 1 < w.size() && (w[i + 1] == "db" || w[i + 1] == "decibeles" || w[i + 1] == "decibel"));
        if (num.isNotEmpty() && num == s.upToFirstOccurrenceOf ("db", false, false).replaceCharacter (',', '.') && hasDb)
        {
            amount = juce::jlimit (0.1f, 24.0f, num.getFloatValue());
            break;
        }
        if (s == "poquito" || s == "apenas" || s == "toque" || s == "pelin" || s == "pelito") { amount = 1.0f; break; }
        if (s == "poco") amount = 2.0f;
        if (s == "bastante") { amount = 3.0f; break; }
        if (s == "mucho" || s == "banda" || s == "muchisimo") { amount = 5.0f; break; }
    }

    // ---- sección
    juce::String secId;
    for (auto& s : w)
    {
        if (s == "drop" || s == "drops") secId = "sec_drop";
        else if (s == "break" || s == "breaks" || s == "intro" || s == "puente" || s == "breakdown") secId = "sec_break";
    }

    // ---- destino: primero por nombre de pista, después por tipo
    std::vector<int> targets;
    const auto used = net.usedSlots();
    for (int j : used)
    {
        const auto name = plain (net.slot (j).name);
        if (name.isEmpty()) continue;
        bool hit = name.length() >= 3 && (" " + t + " ").contains (" " + name + " ");
        if (! hit)
        {
            juce::StringArray nw;
            nw.addTokens (name, " -_", "");
            for (auto& x : nw)
                if (x.length() >= 3 && ! x.containsOnly ("0123456789") && w.contains (x) && typeForWord (x) < 0 && x != "bus") hit = true;
        }
        if (hit) targets.push_back (j);
    }
    if (targets.empty())
    {
        int type = -1;
        for (auto& s : w) if ((type = typeForWord (s)) >= 0) break;
        if (type >= 0)
            for (int j : used)
                if (net.slot (j).type.load() == type || (type == kDrums && net.slot (j).type.load() == kDrumsKick)) targets.push_back (j);
        if (targets.empty())
        {
            res.reply = type >= 0 ? "No hay ningun " + juce::String (kTypes[(size_t) type].name) + " en la Red."
                                  : juce::String ("No encontre ese canal en la Red. Usa el nombre de la pista o el tipo (hat, bajo, voz, lead...).");
            return res;
        }
    }

    // ---- acciones
    juce::StringArray said;
    for (int j : targets)
    {
        const auto name = net.slot (j).name;
        if (what == kMute || what == kUnmute)
        {
            res.actions.push_back ({ j, "mute", what == kMute ? 1.0f : 0.0f });
            said.add (name + (what == kMute ? ": muteado" : ": activado"));
            continue;
        }
        const float delta = what == kUp ? amount : -amount;
        if (secId.isNotEmpty())
        {
            const float now = current (j, secId);
            const float v = juce::jlimit (-12.0f, 12.0f, now + delta);
            res.actions.push_back ({ j, "sec_on", 1.0f });
            res.actions.push_back ({ j, secId, v });
            said.add (name + ": " + (delta > 0 ? "+" : "") + juce::String (delta, 1) + " dB en " + (secId == "sec_drop" ? "el drop" : "el break")
                      + " (queda " + juce::String (v, 1) + " dB)");
        }
        else
        {
            const float now = current (j, "fader");
            const float v = juce::jlimit (-47.9f, 12.0f, now + delta);
            res.actions.push_back ({ j, "fader", v });
            said.add (name + ": " + (delta > 0 ? "+" : "") + juce::String (delta, 1) + " dB (fader " + juce::String (v, 1) + " dB)");
        }
    }
    res.reply = said.joinIntoString (" · ");
    return res;
}
} // namespace satelite::assistant
