#pragma once

// ASISTENTE DE MEZCLA (pedidos en castellano, con IA o con reglas locales).
//
// Todo pedido se convierte en un PLAN exacto: una lista de acciones con canal (ID estable + nombre),
// parámetro, valor actual, valor nuevo y motivo. El plan sale de dos lugares:
//   - la IA (Claude) a través de herramientas con rangos: set_volume, set_eq_band, set_compressor, ...
//   - las reglas locales (sin IA, sin internet): "más brillo al lead", "bajá 2 dB el hat"...
// Antes de aplicar, las reglas de intención del productor se imponen sobre el plan:
//   - el canal correcto: el que nombraste (por nombre o tipo); si hay dos posibles, se pregunta;
//   - "más presente / al frente / que protagonice": el canal pedido nunca baja (se hace lugar bajando otros);
//   - pedidos de tono: el volumen percibido queda igual (compensación medida después de aplicar);
//   - solo se baja el volumen de un canal si se pidió explícitamente.
// Funciones puras (sin audio ni red): el procesador aplica, verifica y registra.

#include <juce_core/juce_core.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <vector>
#include "Network.h"
#include "Assistant.h"

namespace satelite::agent
{
inline juce::String u8 (const char* s) { return juce::String::fromUTF8 (s); }

// ---------------------------------------------------------------------------------------------- IDs
inline juce::String uidText (juce::uint32 uid)
{
    return juce::String::toHexString ((int) (uid & 0xffffffu)).paddedLeft ('0', 6).toUpperCase();
}

inline juce::uint32 parseUid (const juce::String& s)
{
    auto t = s.trim().toUpperCase();
    if (t.startsWith ("ID")) t = t.substring (2);
    t = t.removeCharacters ("#: ").trim();
    if (t.isEmpty() || t.length() > 8 || ! t.containsOnly ("0123456789ABCDEF")) return 0;
    return (juce::uint32) t.getHexValue32();
}

// ---------------------------------------------------------------------------------------------- canales
// Foto de un canal (instancia) de la Red en el momento del pedido
struct Channel
{
    juce::uint32 uid = 0;
    int slot = -1;
    juce::uint32 serial = 0;
    juce::String name;
    int type = kOtro, level = kCanal, group = kNinguno;
    float lufsOut = -100.0f;      // corto plazo a la salida
    float lufsActive = -100.0f;   // loudness activo medido (misma sección para todos)
    float gainDb = -100.0f;       // ganancia del canal ahora (salida - entrada, corto plazo)
    float peakDb = -100.0f;       // pico de salida reciente
    bool muted = false;
    int section = 0;              // sección que suena (0 ninguna, 1 drop, 2 break)
    std::array<float, 9> oct {};  // espectro de salida por octava (63 Hz .. 16 kHz)
    std::map<juce::String, float> params;
    juce::StringArray locked;     // parámetros bloqueados por la IA

    float param (const juce::String& id, float def = 0.0f) const
    {
        auto it = params.find (id);
        return it != params.end() ? it->second : def;
    }
    juce::String label() const { return name + " (ID " + uidText (uid) + ")"; }
};

inline const Channel* findChannel (const std::vector<Channel>& chans, juce::uint32 uid)
{
    for (auto& c : chans) if (c.uid == uid) return &c;
    return nullptr;
}

// ---------------------------------------------------------------------------------------------- parámetros
struct Spec { const char* id; float lo, hi; bool discrete; const char* label; const char* unit; };

inline const std::vector<Spec>& specs()
{
    static const std::vector<Spec> s {
        { "fader",      -48.0f,   12.0f, false, "Volumen (fader)", "dB" },
        { "mute",         0.0f,    1.0f, true,  "Mute", "" },
        { "out_gain",   -24.0f,   12.0f, false, "Salida", "dB" },
        { "sec_on",       0.0f,    1.0f, true,  "Secciones", "" },
        { "sec_drop",   -12.0f,   12.0f, false, "Volumen en el drop", "dB" },
        { "sec_break",  -12.0f,   12.0f, false, "Volumen en el break", "dB" },
        { "eq_on",        0.0f,    1.0f, true,  "EQ", "" },
        { "comp_on",      0.0f,    1.0f, true,  "Compresor", "" },
        { "comp_thr",   -60.0f,    0.0f, false, "Comp umbral", "dB" },
        { "comp_ratio",   1.0f,   20.0f, false, "Comp ratio", ":1" },
        { "comp_att",     0.1f,  100.0f, false, "Comp ataque", "ms" },
        { "comp_rel",    10.0f, 1000.0f, false, "Comp release", "ms" },
        { "comp_mix",     0.0f,  100.0f, false, "Comp mezcla", "%" },
        { "width",        0.0f,  200.0f, false, "Ancho", "%" },
        { "pan",       -100.0f,  100.0f, false, "Paneo", "%" },
        { "rv_on",        0.0f,    1.0f, true,  "Reverb", "" },
        { "rv_send",    -40.0f,    0.0f, false, "Reverb envio", "dB" },
        { "dl_on",        0.0f,    1.0f, true,  "Delay", "" },
        { "dl_send",    -40.0f,    0.0f, false, "Delay envio", "dB" },
        { "sat_on",       0.0f,    1.0f, true,  "Saturacion", "" },
        { "sat_mode",     0.0f,    2.0f, true,  "Saturacion caracter", "" },
        { "sat_drive",    0.0f,   24.0f, false, "Saturacion drive", "dB" },
        { "sat_mix",      0.0f,  100.0f, false, "Saturacion mezcla", "%" },
        { "ts_on",        0.0f,    1.0f, true,  "Transientes", "" },
        { "ts_att",     -12.0f,   12.0f, false, "Transientes ataque", "dB" },
        { "ts_sus",     -12.0f,   12.0f, false, "Transientes sustain", "dB" },
        { "hpf_on",       0.0f,    1.0f, true,  "HPF", "" },
        { "hpf_freq",    20.0f, 1000.0f, false, "HPF frecuencia", "Hz" },
        { "lpf_on",       0.0f,    1.0f, true,  "LPF", "" },
        { "lpf_freq",  1000.0f, 20000.0f, false, "LPF frecuencia", "Hz" },
    };
    return s;
}

inline bool eqParam (const juce::String& id, int& band, juce::String& what)
{
    if (! id.startsWith ("eq") || id.length() < 5 || id[3] != '_') return false;
    band = id[2] - '1';
    what = id.substring (4);
    return band >= 0 && band < 4;
}

// Rango y nombre de un parámetro que el asistente puede mover. false = no permitido.
inline bool specFor (const juce::String& id, Spec& out)
{
    for (auto& s : specs())
        if (id == s.id) { out = s; return true; }
    int b; juce::String w;
    if (eqParam (id, b, w))
    {
        if (w == "on")    { out = { "", 0.0f, 1.0f, true, "", "" }; return true; }
        if (w == "shape") { out = { "", 0.0f, 2.0f, true, "", "" }; return true; }
        if (w == "freq")  { out = { "", 20.0f, 20000.0f, false, "", "Hz" }; return true; }
        if (w == "gain")  { out = { "", -18.0f, 18.0f, false, "", "dB" }; return true; }
        if (w == "q")     { out = { "", 0.3f, 10.0f, false, "", "" }; return true; }
    }
    return false;
}

inline juce::String paramLabel (const juce::String& id)
{
    int b; juce::String w;
    if (eqParam (id, b, w))
    {
        const auto n = "EQ banda " + juce::String (b + 1) + " ";
        if (w == "on") return n + "activa";
        if (w == "shape") return n + "forma";
        if (w == "freq") return n + "frecuencia";
        if (w == "gain") return n + "ganancia";
        if (w == "q") return n + "Q";
    }
    if (id == "rv_send") return u8 ("Reverb env\xc3\xado");
    if (id == "dl_send") return u8 ("Delay env\xc3\xado");
    if (id == "sat_on") return u8 ("Saturaci\xc3\xb3n");
    if (id == "sat_mode") return u8 ("Saturaci\xc3\xb3n car\xc3\xa1" "cter");
    if (id == "sat_drive") return u8 ("Saturaci\xc3\xb3n drive");
    if (id == "sat_mix") return u8 ("Saturaci\xc3\xb3n mezcla");
    Spec s;
    if (specFor (id, s) && s.label[0] != 0) return s.label;
    return id;
}

inline juce::String formatValue (const juce::String& id, float v)
{
    int b; juce::String w;
    const bool isEq = eqParam (id, b, w);
    if (isEq && w == "shape")
    {
        static const char* shapes[] { "shelf grave", "campana", "shelf agudo" };
        return u8 (shapes[juce::jlimit (0, 2, (int) std::lround (v))]);
    }
    if (id == "sat_mode")
    {
        static const char* modes[] { "cinta", "v\xc3\xa1lvula", "transistor" };
        return u8 (modes[juce::jlimit (0, 2, (int) std::lround (v))]);
    }
    if (id == "mute") return v > 0.5f ? "muteado" : "sin mute";
    Spec s;
    if (! specFor (id, s)) return juce::String (v, 2);
    if (s.discrete && s.hi <= 1.0f) return v > 0.5f ? "prendido" : "apagado";
    const juce::String unit = s.unit;
    const float a = std::fabs (v);
    const int dec = unit == "Hz" || a >= 100.0f ? 0 : 1;
    juce::String num = juce::String (v, dec);
    if (unit == "dB" && v > 0.04f) num = "+" + num;
    return num + (unit.isNotEmpty() ? (unit == ":1" ? unit : " " + unit) : juce::String());
}

// Parámetros que son "volumen del canal": bajarlos baja el elemento
inline bool isLevelParam (const juce::String& id)
{
    return id == "fader" || id == "out_gain" || id == "sec_drop" || id == "sec_break" || id == "mute";
}

inline bool lowersLevel (const juce::String& id, float before, float after)
{
    if (id == "mute") return after > 0.5f && before < 0.5f;
    return isLevelParam (id) && after < before - 0.05f;
}

// ---------------------------------------------------------------------------------------------- plan
struct Action
{
    juce::String tool;
    juce::uint32 uid = 0;
    int slot = -1;
    juce::uint32 serial = 0;
    juce::String channel;     // nombre del canal
    juce::String param;
    float before = 0.0f, after = 0.0f;
    juce::String reason;
    bool makeup = false;      // compensación de volumen agregada por el plugin
};

struct Plan
{
    juce::String source;                   // "IA" o "reglas"
    juce::String intent;                   // presencia, tono, volumen_subir, volumen_bajar, espacio, ...
    std::vector<juce::uint32> targets;     // canales sobre los que es el pedido
    std::set<juce::uint32> mayLower;       // canales que el productor pidió bajar (o mutear)
    juce::String section;                  // "drop" / "break" si el pedido es de una sección
    std::vector<Action> actions;
    juce::String question;                 // hay que preguntar: no se aplica nada
    juce::StringArray options;
    juce::String explanation;
    juce::StringArray notes;               // lo rechazado o corregido, y por qué
    bool keepLevel = false;                // tono: el volumen percibido queda igual
    bool atLeastLevel = true;              // el canal pedido queda igual o más fuerte (salvo que se pida bajar)
    bool peakAdjust = false;               // pidió ajustar los picos del master a -6 dBFS (todos los canales juntos)
};

// "ajustá los picos del master a -6", "picos a -6", "headroom del master"
inline bool isPeakRequest (const juce::String& text)
{
    const auto t = assistant::plain (text);
    const bool pico = t.contains ("pico") || t.contains ("peak") || t.contains ("headroom");
    const bool where = t.contains ("master") || t.contains ("-6") || t.contains ("6 db") || t.contains ("6db") || t.contains ("ajust");
    return pico && where;
}

inline bool hasTarget (const Plan& p, juce::uint32 uid) { return std::find (p.targets.begin(), p.targets.end(), uid) != p.targets.end(); }

// Agrega (o reemplaza) una acción con el valor actual del canal. Recorta al rango sin invertir la dirección.
inline bool addAction (Plan& p, const Channel& c, const juce::String& tool, const juce::String& id, float value, const juce::String& reason)
{
    Spec s;
    if (! specFor (id, s)) { p.notes.add (c.name + ": " + id + u8 (" no se puede cambiar desde el asistente")); return false; }
    if (! std::isfinite (value)) { p.notes.add (c.name + ": " + paramLabel (id) + u8 (" con valor inv\xc3\xa1lido")); return false; }
    const float before = c.param (id, value);
    float v = juce::jlimit (s.lo, s.hi, value);
    if (s.discrete) v = (float) std::lround (v);
    if ((value > before && v < before) || (value < before && v > before))
    {
        p.notes.add (c.name + ": " + paramLabel (id) + u8 (" fuera de rango"));
        return false;
    }
    for (auto& a : p.actions)
        if (a.uid == c.uid && a.param == id) { a.after = v; a.reason = reason; a.tool = tool; return true; }
    if (std::fabs (v - before) < 1.0e-4f && ! s.discrete) return true;   // ya está así
    if (s.discrete && (int) std::lround (v) == (int) std::lround (before)) return true;
    Action a;
    a.tool = tool; a.uid = c.uid; a.slot = c.slot; a.serial = c.serial; a.channel = c.name;
    a.param = id; a.before = before; a.after = v; a.reason = reason;
    p.actions.push_back (a);
    return true;
}

// ---------------------------------------------------------------------------------------------- texto del productor
struct TextIntent
{
    std::vector<juce::uint32> mentioned;   // canales nombrados (por nombre o por tipo)
    juce::String question;                 // si es ambiguo: qué preguntar
    juce::StringArray options;
    bool down = false, up = false, mute = false, unmute = false, presence = false;
    juce::String tone;                     // brillo+ brillo- cuerpo+ cuerpo- pegada+ ancho+ ancho- reverb+ reverb- delay+ comp+ sat+
    float amount = 0.0f;                   // dB pedidos (0 = no dijo cuánto)
    juce::String section;                  // drop / break
    bool understood() const { return down || up || mute || unmute || presence || tone.isNotEmpty(); }
};

inline bool startsAny (const juce::String& s, std::initializer_list<const char*> l)
{
    for (auto* k : l) if (s.startsWith (k)) return true;
    return false;
}

inline bool isAny (const juce::String& s, std::initializer_list<const char*> l)
{
    for (auto* k : l) if (s == k) return true;
    return false;
}

inline TextIntent readText (const juce::String& text, const std::vector<Channel>& chans)
{
    TextIntent ti;
    const juce::String t = assistant::plain (text);
    juce::StringArray w;
    w.addTokens (t, " ,;:!?\"'()/", "");
    for (auto& s : w) s = s.trimCharactersAtEnd (".");
    w.removeEmptyStrings();

    // ---- qué se pide
    for (int i = 0; i < w.size(); ++i)
    {
        const auto& s = w[i];
        const auto prev = i > 0 ? w[i - 1] : juce::String();
        const auto next = i + 1 < w.size() ? w[i + 1] : juce::String();
        const bool menos = prev == "menos";

        if (s.startsWith ("desmut")) ti.unmute = true;
        else if (startsAny (s, { "mute", "silenci" })) ti.mute = true;
        else if ((s.startsWith ("sub") && ! isAny (s, { "sub", "subs" })) || startsAny (s, { "levant", "aument" })) ti.up = true;
        else if ((s.startsWith ("baj") && ! isAny (s, { "bajo", "bajos" })) || startsAny (s, { "atenu", "reduc" })) ti.down = true;
        else if (s == "menos" && isAny (next, { "volumen", "fuerte", "nivel" })) ti.down = true;
        else if (s == "mas" && isAny (next, { "fuerte", "volumen", "alto" })) ti.up = true;
        else if (s == "mas" && isAny (next, { "despacio", "bajito" })) ti.down = true;
        else if (isAny (s, { "escuche", "escuchen", "oiga", "oigan", "note", "noten" }) && next == "menos") ti.down = true;
        else if (isAny (s, { "escuche", "escuchen", "oiga", "oigan", "note", "noten" }) && next == "mas") ti.presence = true;
        else if (startsAny (s, { "present", "frente", "adelante", "protagon", "destaq", "destac", "resalt", "sobresal" })) ti.presence = true;

        // tono
        if (startsAny (s, { "brill", "agudo", "aire" }))                  ti.tone = menos ? "brillo-" : "brillo+";
        else if (startsAny (s, { "oscur", "opac", "apagad" }))            ti.tone = "brillo-";
        else if (startsAny (s, { "gord", "cuerpo", "grues", "redond", "peso" })) ti.tone = "cuerpo+";
        else if (s == "graves")                                           ti.tone = menos ? "cuerpo-" : "cuerpo+";
        else if (startsAny (s, { "flac", "barro", "embarr" }))            ti.tone = "cuerpo-";
        else if (startsAny (s, { "pegue", "peguen", "pegada", "punch", "golpe", "ataque" })) ti.tone = "pegada+";
        else if (startsAny (s, { "abiert", "abri", "ancho", "amplio", "estereo" })) ti.tone = menos ? "ancho-" : "ancho+";
        else if (startsAny (s, { "cerrad", "angost", "mono", "centrad" })) ti.tone = "ancho-";
        else if (startsAny (s, { "reverb", "ambiente", "profundidad" }) || s == "espacio") ti.tone = menos ? "reverb-" : "reverb+";
        else if (s == "seco" || s == "seca" || s == "secos")              ti.tone = "reverb-";
        else if (s == "delay" || s == "eco")                              ti.tone = menos ? "delay-" : "delay+";
        else if (startsAny (s, { "comprim", "compres", "controlad", "parej" })) ti.tone = "comp+";
        else if (startsAny (s, { "calid", "satur", "sucio", "crunch", "calor" })) ti.tone = "sat+";

        // cuánto
        if (ti.amount == 0.0f)
        {
            auto num = s.retainCharacters ("0123456789.,").replaceCharacter (',', '.');
            const bool hasDb = s.endsWith ("db") || isAny (next, { "db", "decibeles", "decibel" });
            if (num.isNotEmpty() && num == s.upToFirstOccurrenceOf ("db", false, false).replaceCharacter (',', '.') && hasDb)
                ti.amount = juce::jlimit (0.1f, 24.0f, num.getFloatValue());
            else if (isAny (s, { "poquito", "apenas", "toque", "pelin", "pelito" })) ti.amount = 1.0f;
            else if (s == "poco" && prev != "muy") ti.amount = 2.0f;
            else if (s == "bastante") ti.amount = 3.0f;
            else if (isAny (s, { "mucho", "muchisimo" })) ti.amount = 5.0f;
        }

        if (isAny (s, { "drop", "drops" })) ti.section = "drop";
        else if (isAny (s, { "break", "breaks", "intro", "breakdown", "puente" })) ti.section = "break";
    }
    if (ti.mute && ti.unmute) ti.mute = false;
    // "más brillo", "más presente": "más" solo, sin otra cosa, es subir
    if (! ti.understood() && w.contains ("mas")) ti.up = true;
    // pedidos de tono con "bajá" ("bajá los agudos del pad"): es tono, no volumen
    if (ti.tone.isNotEmpty() && ti.down && ! w.contains ("volumen") && ti.amount == 0.0f) ti.down = false;

    // ---- a qué canal. Un ID escrito ("Lead (ID 3F2A1C)", la respuesta a una pregunta) manda sobre todo lo demás.
    for (auto& s : w)
        if (s.length() == 6)
            if (const auto u = parseUid (s); u != 0)
                for (auto& c : chans)
                    if (c.uid == u && std::find (ti.mentioned.begin(), ti.mentioned.end(), u) == ti.mentioned.end()) ti.mentioned.push_back (u);
    if (! ti.mentioned.empty()) return ti;

    const bool plural = w.contains ("todos") || w.contains ("todas") || w.contains ("ambos") || (w.contains ("los") && w.contains ("dos"));
    std::vector<const Channel*> byName;
    for (auto& c : chans)
    {
        const auto n = assistant::plain (c.name).trim();
        if (n.isEmpty()) continue;
        bool hit = n.length() >= 2 && (" " + w.joinIntoString (" ") + " ").contains (" " + n + " ");
        if (! hit)
        {
            juce::StringArray nw;
            nw.addTokens (n, " -_", "");
            for (auto& x : nw)
                if (x.length() >= 3 && ! x.containsOnly ("0123456789") && w.contains (x) && assistant::typeForWord (x) < 0 && x != "bus") hit = true;
        }
        if (hit) byName.push_back (&c);
    }
    // el mismo nombre en dos canales (pista duplicada): se pregunta
    for (auto* a : byName)
    {
        std::vector<const Channel*> same;
        for (auto* b : byName) if (assistant::plain (b->name) == assistant::plain (a->name)) same.push_back (b);
        if (same.size() > 1 && ! plural)
        {
            ti.question = u8 ("Hay ") + juce::String ((int) same.size()) + u8 (" canales que se llaman \"") + a->name + u8 ("\". \xc2\xbf" "Cu\xc3\xa1l quer\xc3\xa9s cambiar?");
            for (auto* b : same) ti.options.add (b->label());
            return ti;
        }
    }
    for (auto* c : byName) ti.mentioned.push_back (c->uid);

    for (int i = 0; i < w.size(); ++i)
    {
        const int type = assistant::typeForWord (w[i]);
        if (type < 0) continue;
        bool coveredByName = false;
        for (auto* c : byName) if (c->type == type || (type == kKick && c->type == kDrumsKick) || (type == kDrums && c->type == kDrumsKick)) coveredByName = true;
        if (coveredByName) continue;
        std::vector<const Channel*> same;
        for (auto& c : chans)
            if (c.type == type || (type == kDrums && c.type == kDrumsKick)) same.push_back (&c);
        const bool pluralWord = w[i].endsWith ("s") && ! isAny (w[i], { "bass", "vos" });
        if (same.empty())
        {
            ti.question = u8 ("No hay ning\xc3\xban canal de tipo ") + kTypes[(size_t) type].name + u8 (" conectado. \xc2\xbf" "A cu\xc3\xa1l te refer\xc3\xads?");
            for (auto& c : chans) ti.options.add (c.label());
            return ti;
        }
        if (same.size() > 1 && ! plural && ! pluralWord)
        {
            ti.question = u8 ("Hay ") + juce::String ((int) same.size()) + " canales de tipo " + kTypes[(size_t) type].name
                          + u8 (". \xc2\xbf" "Cu\xc3\xa1l quer\xc3\xa9s cambiar? (Si son todos, dec\xc3\xad \"los ") + w[i] + "s\")";
            for (auto* c : same) ti.options.add (c->label());
            return ti;
        }
        for (auto* c : same)
            if (std::find (ti.mentioned.begin(), ti.mentioned.end(), c->uid) == ti.mentioned.end()) ti.mentioned.push_back (c->uid);
    }
    return ti;
}

// ---------------------------------------------------------------------------------------------- reglas locales
// Banda de octava dominante del canal y los otros que chocan ahí (para hacerle lugar)
inline std::vector<const Channel*> colliders (const Channel& t, const std::vector<Channel>& chans, const Plan& p)
{
    std::vector<const Channel*> out;
    const bool low = t.type == kKick || t.type == kBajo || t.type == kDrumsKick;
    int best = -1;
    for (int k = low ? 0 : 2; k <= (low ? 2 : 7); ++k)
        if (t.oct[(size_t) k] > -80.0f && (best < 0 || t.oct[(size_t) k] > t.oct[(size_t) best])) best = k;
    if (best < 0) return out;
    std::vector<std::pair<float, const Channel*>> cand;
    for (auto& o : chans)
    {
        if (o.uid == t.uid || hasTarget (p, o.uid) || o.type == kMixBus || o.level == kBus || o.muted) continue;
        const float e = o.oct[(size_t) best];
        if (e > -80.0f && e > t.oct[(size_t) best] - 6.0f) cand.push_back ({ e, &o });
    }
    std::sort (cand.begin(), cand.end(), [] (auto& a, auto& b) { return a.first > b.first; });
    for (size_t k = 0; k < cand.size() && k < 2; ++k) out.push_back (cand[k].second);
    return out;
}

inline void eqMove (Plan& p, const Channel& c, int band, int shape, float freq, float gainDelta, float q, const juce::String& reason)
{
    const auto id = [band] (const char* w) { return "eq" + juce::String (band + 1) + "_" + w; };
    if (c.param ("eq_on", 1.0f) < 0.5f) addAction (p, c, "set_eq_band", "eq_on", 1.0f, reason);
    const bool same = c.param (id ("on")) > 0.5f && (int) std::lround (c.param (id ("shape"), (float) shape)) == shape;
    const float g = same ? c.param (id ("gain")) + gainDelta : gainDelta;
    addAction (p, c, "set_eq_band", id ("on"), 1.0f, reason);
    if (! same)
    {
        addAction (p, c, "set_eq_band", id ("shape"), (float) shape, reason);
        addAction (p, c, "set_eq_band", id ("freq"), freq, reason);
        addAction (p, c, "set_eq_band", id ("q"), q, reason);
    }
    addAction (p, c, "set_eq_band", id ("gain"), juce::jlimit (-12.0f, 12.0f, g), reason);
}

inline void levelMove (Plan& p, const Channel& c, float delta, const juce::String& section, const juce::String& reason)
{
    if (section.isNotEmpty())
    {
        const juce::String id = section == "drop" ? "sec_drop" : "sec_break";
        addAction (p, c, "set_section_volume", "sec_on", 1.0f, reason);
        addAction (p, c, "set_section_volume", id, juce::jlimit (-12.0f, 12.0f, c.param (id) + delta), reason);
    }
    else
        addAction (p, c, "set_volume", "fader", juce::jlimit (-48.0f, 12.0f, c.param ("fader") + delta), reason);
}

inline void toneMove (Plan& p, const Channel& c, const juce::String& tone, float amount)
{
    const float a = amount > 0.0f ? amount : 2.5f;
    const bool low = c.type == kKick || c.type == kBajo || c.type == kDrumsKick;
    if (tone == "brillo+")      eqMove (p, c, 3, 2, 8000.0f, +a, 0.7f, u8 ("m\xc3\xa1s brillo (shelf de agudos)"));
    else if (tone == "brillo-") eqMove (p, c, 3, 2, 8000.0f, -a, 0.7f, u8 ("menos brillo (shelf de agudos)"));
    else if (tone == "cuerpo+") eqMove (p, c, 0, 0, low ? 80.0f : 180.0f, +a, 0.7f, u8 ("m\xc3\xa1s cuerpo (shelf de graves)"));
    else if (tone == "cuerpo-") eqMove (p, c, 1, 1, low ? 200.0f : 300.0f, -a, 1.0f, u8 ("menos barro en los graves-medios"));
    else if (tone == "pegada+")
    {
        addAction (p, c, "set_transients", "ts_on", 1.0f, u8 ("m\xc3\xa1s pegada en el ataque"));
        addAction (p, c, "set_transients", "ts_att", juce::jlimit (-12.0f, 12.0f, c.param ("ts_att") + (amount > 0.0f ? amount : 4.0f)), u8 ("m\xc3\xa1s pegada en el ataque"));
    }
    else if (tone == "ancho+")  addAction (p, c, "set_width", "width", juce::jmin (200.0f, c.param ("width", 100.0f) + 30.0f), u8 ("m\xc3\xa1s abierto"));
    else if (tone == "ancho-")  addAction (p, c, "set_width", "width", juce::jmax (0.0f, c.param ("width", 100.0f) - 30.0f), u8 ("m\xc3\xa1s cerrado"));
    else if (tone == "reverb+" || tone == "reverb-" || tone == "delay+" || tone == "delay-")
    {
        const bool rv = tone.startsWith ("reverb");
        const juce::String on = rv ? "rv_on" : "dl_on", send = rv ? "rv_send" : "dl_send";
        const bool more = tone.endsWithChar ('+');
        const float cur = c.param (on) > 0.5f ? c.param (send, -20.0f) : (more ? -24.0f : c.param (send, -20.0f));
        addAction (p, c, "set_send", on, more || c.param (on) > 0.5f ? 1.0f : 0.0f, rv ? "reverb" : "delay");
        addAction (p, c, "set_send", send, juce::jlimit (-40.0f, 0.0f, cur + (more ? 4.0f : -4.0f)), more ? u8 ("m\xc3\xa1s ") + (rv ? "reverb" : "delay") : u8 ("menos ") + (rv ? "reverb" : "delay"));
    }
    else if (tone == "comp+")
    {
        addAction (p, c, "set_compressor", "comp_on", 1.0f, u8 ("m\xc3\xa1s controlado"));
        addAction (p, c, "set_compressor", "comp_ratio", juce::jmax (3.0f, c.param ("comp_ratio", 2.0f)), u8 ("m\xc3\xa1s controlado"));
        addAction (p, c, "set_compressor", "comp_thr", juce::jlimit (-60.0f, 0.0f, c.param ("comp_thr", -20.0f) - 4.0f), u8 ("m\xc3\xa1s controlado"));
    }
    else if (tone == "sat+")
    {
        addAction (p, c, "set_saturation", "sat_on", 1.0f, u8 ("m\xc3\xa1s c\xc3\xa1lido"));
        addAction (p, c, "set_saturation", "sat_drive", juce::jlimit (0.0f, 24.0f, (c.param ("sat_on") > 0.5f ? c.param ("sat_drive", 3.0f) : 0.0f) + 4.0f), u8 ("m\xc3\xa1s c\xc3\xa1lido"));
    }
}

inline bool toneKeepsLevel (const juce::String& tone)
{
    return tone.isNotEmpty() && ! tone.startsWith ("reverb") && ! tone.startsWith ("delay");
}

// Plan con reglas locales (sin IA)
inline Plan planFromText (const juce::String& text, const std::vector<Channel>& chans)
{
    Plan p;
    p.source = "reglas";
    if (isPeakRequest (text))
    {
        p.intent = "picos_master";
        p.peakAdjust = true;
        p.explanation = u8 ("Ajustar los picos del master a -6 dBFS moviendo todos los canales lo mismo.");
        return p;
    }
    const auto ti = readText (text, chans);
    if (ti.question.isNotEmpty()) { p.question = ti.question; p.options = ti.options; return p; }
    if (ti.mentioned.empty())
    {
        p.question = u8 ("No encontr\xc3\xa9 a qu\xc3\xa9 canal te refer\xc3\xads. Us\xc3\xa1 el nombre de la pista o el tipo (kick, bajo, hat, lead, pad, voz...).");
        for (auto& c : chans) p.options.add (c.label());
        return p;
    }
    if (! ti.understood())
    {
        p.question = u8 ("No entend\xc3\xad qu\xc3\xa9 cambiar. Prob\xc3\xa1 con: \"m\xc3\xa1s brillo al lead\", \"baj\xc3\xa1 2 dB el hat\", \"voz al frente en el drop\".");
        return p;
    }
    p.targets = ti.mentioned;
    p.section = ti.section;
    for (auto uid : ti.mentioned)
    {
        const auto* c = findChannel (chans, uid);
        if (c == nullptr) continue;
        if (ti.mute || ti.unmute)
        {
            addAction (p, *c, "set_mute", "mute", ti.mute ? 1.0f : 0.0f, ti.mute ? "mute pedido" : "desmute pedido");
            if (ti.mute) p.mayLower.insert (uid);
            continue;
        }
        if (ti.tone.isNotEmpty()) toneMove (p, *c, ti.tone, ti.amount);
        if (ti.presence)
        {
            levelMove (p, *c, ti.amount > 0.0f ? ti.amount : 1.5f, ti.section, u8 ("m\xc3\xa1s presente"));
            for (auto* o : colliders (*c, chans, p))
                addAction (p, *o, "set_volume", "fader", juce::jlimit (-48.0f, 12.0f, o->param ("fader") - 1.5f), u8 ("le hace lugar a ") + c->name);
        }
        else if (ti.up && ti.tone.isEmpty())
            levelMove (p, *c, ti.amount > 0.0f ? ti.amount : 2.0f, ti.section, u8 ("subir pedido"));
        else if (ti.down && ti.tone.isEmpty())
        {
            levelMove (p, *c, -(ti.amount > 0.0f ? ti.amount : 2.0f), ti.section, u8 ("bajar pedido"));
            p.mayLower.insert (uid);
        }
    }
    p.intent = ti.presence ? "presencia" : ti.tone.isNotEmpty() ? "tono" : ti.down ? "volumen_bajar" : ti.up ? "volumen_subir" : (ti.mute ? "mute" : "otro");
    p.keepLevel = toneKeepsLevel (ti.tone) && ! ti.presence && ! ti.up && ! ti.down;
    return p;
}

// ---------------------------------------------------------------------------------------------- IA: herramientas
inline juce::var jObj (const std::vector<std::pair<juce::String, juce::var>>& kv)
{
    auto* o = new juce::DynamicObject();
    for (auto& p : kv) o->setProperty (p.first, p.second);
    return juce::var (o);
}

inline juce::var sType (const char* type, const juce::String& desc) { return jObj ({ { "type", type }, { "description", desc } }); }

inline juce::var sEnum (const juce::StringArray& values, const juce::String& desc)
{
    juce::Array<juce::var> e;
    for (auto& v : values) e.add (v);
    return jObj ({ { "type", "string" }, { "enum", e }, { "description", desc } });
}

inline juce::var makeTool (const char* name, const juce::String& desc, const std::vector<std::pair<juce::String, juce::var>>& props)
{
    auto* p = new juce::DynamicObject();
    juce::Array<juce::var> req;
    for (auto& kv : props) { p->setProperty (kv.first, kv.second); req.add (kv.first); }
    auto schema = jObj ({ { "type", "object" }, { "additionalProperties", false }, { "properties", juce::var (p) }, { "required", req } });
    // sin "strict": con 13 herramientas la API rechaza la gramática compilada ("too large"). Los rangos, IDs y
    // reglas se validan igual en el plugin (resolve, num, reglas de intención) antes de aplicar nada.
    return jObj ({ { "name", name }, { "description", desc }, { "input_schema", schema } });
}

inline std::vector<std::pair<juce::String, juce::var>> chanProps()
{
    return { { "canal_id", sType ("string", u8 ("ID del canal, exactamente como figura en la tabla de canales (6 caracteres, por ejemplo 3F2A1C).")) },
             { "canal_nombre", sType ("string", u8 ("Nombre del canal, exactamente como figura en la tabla.")) } };
}

inline std::vector<std::pair<juce::String, juce::var>> with (std::vector<std::pair<juce::String, juce::var>> a, const std::vector<std::pair<juce::String, juce::var>>& b)
{
    for (auto& x : b) a.push_back (x);
    a.push_back ({ "motivo", sType ("string", u8 ("Por qu\xc3\xa9, en una frase corta.")) });
    return a;
}

inline juce::var toolDefinitions()
{
    juce::Array<juce::var> t;
    auto canal = jObj ({ { "type", "object" }, { "additionalProperties", false },
                         { "properties", jObj (chanProps()) }, { "required", juce::Array<juce::var> { "canal_id", "canal_nombre" } } });
    t.add (makeTool ("entender_pedido",
                     u8 ("Llamala SIEMPRE primero: qu\xc3\xa9 entendiste del pedido y sobre qu\xc3\xa9 canales es."),
                     { { "intencion", sEnum ({ "presencia", "tono", "volumen_subir", "volumen_bajar", "espacio", "dinamica", "ancho", "mute", "consulta", "otro" },
                                             u8 ("presencia = que se escuche m\xc3\xa1s / al frente / protagonice; tono = brillo, cuerpo, color; "
                                                 "volumen_bajar SOLO si el productor pidi\xc3\xb3 bajar el volumen.")) },
                       { "canales_objetivo", jObj ({ { "type", "array" }, { "items", canal }, { "description", u8 ("Canales que nombr\xc3\xb3 el productor.") } }) },
                       { "resumen", sType ("string", u8 ("El pedido en una frase.")) } }));
    t.add (makeTool ("preguntar",
                     u8 ("Si el pedido es ambiguo (dos canales posibles, un canal que no existe o no se entiende qu\xc3\xa9 cambiar), pregunt\xc3\xa1 en vez de adivinar. "
                         "No llames a ninguna otra herramienta junto con esta."),
                     { { "pregunta", sType ("string", u8 ("La pregunta, corta.")) },
                       { "opciones", jObj ({ { "type", "array" }, { "items", sType ("string", "Una opcion") }, { "description", u8 ("Opciones posibles (por ejemplo los canales con su ID).") } }) } }));
    t.add (makeTool ("set_volume", u8 ("Fader del canal (volumen). Rango -48 a +12 dB. Solo para bajar si el productor lo pidi\xc3\xb3."),
                     with (chanProps(), { { "db_actual", sType ("number", "Valor actual del fader en dB (de la tabla).") },
                                          { "db_nuevo", sType ("number", "Valor nuevo del fader en dB (-48 a 12).") } })));
    t.add (makeTool ("set_section_volume", u8 ("Volumen extra del canal solo en el drop o solo en el break (-12 a +12 dB, relativo al fader)."),
                     with (chanProps(), { { "seccion", sEnum ({ "drop", "break" }, u8 ("Secci\xc3\xb3n.")) },
                                          { "db_nuevo", sType ("number", u8 ("Valor nuevo en dB para esa secci\xc3\xb3n (-12 a 12).")) } })));
    t.add (makeTool ("set_eq_band", u8 ("Una banda del EQ del canal (4 bandas). Frecuencia 20 a 20000 Hz, ganancia -18 a +18 dB, Q 0.3 a 10. "
                                        "Para recortar otros canales que chocan, us\xc3\xa1 ganancia negativa en campana."),
                     with (chanProps(), { { "banda", sType ("integer", "Banda 1 a 4 (1 suele ser graves, 4 agudos).") },
                                          { "forma", sEnum ({ "grave_shelf", "campana", "agudo_shelf" }, "Forma del filtro.") },
                                          { "frecuencia_hz", sType ("number", "Frecuencia en Hz.") },
                                          { "ganancia_db", sType ("number", "Ganancia en dB.") },
                                          { "q", sType ("number", "Q (ancho de la campana).") } })));
    t.add (makeTool ("set_compressor", u8 ("Compresor del canal. Umbral -60 a 0 dB, ratio 1 a 20, ataque 0.1 a 100 ms, release 10 a 1000 ms, mezcla 0 a 100 %."),
                     with (chanProps(), { { "umbral_db", sType ("number", "Umbral en dB.") }, { "ratio", sType ("number", "Ratio.") },
                                          { "ataque_ms", sType ("number", "Ataque en ms.") }, { "release_ms", sType ("number", "Release en ms.") },
                                          { "mezcla_pct", sType ("number", "Mezcla (paralela) en %.") } })));
    t.add (makeTool ("set_transients", u8 ("Moldeador de transientes: ataque y sustain, -12 a +12 dB (m\xc3\xa1s ataque = m\xc3\xa1s pegada)."),
                     with (chanProps(), { { "ataque_db", sType ("number", "Ataque en dB.") }, { "sustain_db", sType ("number", "Sustain en dB.") } })));
    t.add (makeTool ("set_width", u8 ("Ancho est\xc3\xa9reo (0 a 200 %, 100 = original) y paneo (-100 izquierda a +100 derecha)."),
                     with (chanProps(), { { "ancho_pct", sType ("number", "Ancho en %.") }, { "paneo_pct", sType ("number", "Paneo en %.") } })));
    t.add (makeTool ("set_send", u8 ("Env\xc3\xado a la reverb o al delay internos del canal (-40 a 0 dB). Se prende el efecto."),
                     with (chanProps(), { { "efecto", sEnum ({ "reverb", "delay" }, "Efecto.") },
                                          { "envio_db", sType ("number", u8 ("Env\xc3\xado en dB.")) } })));
    t.add (makeTool ("set_saturation", u8 ("Saturaci\xc3\xb3n del canal (drive 0 a 24 dB, mezcla 0 a 100 %). Compensa el nivel sola."),
                     with (chanProps(), { { "caracter", sEnum ({ "cinta", "valvula", "transistor" }, u8 ("Car\xc3\xa1" "cter.")) },
                                          { "drive_db", sType ("number", "Drive en dB.") }, { "mezcla_pct", sType ("number", "Mezcla en %.") } })));
    t.add (makeTool ("set_filter", u8 ("Filtro pasa altos (hpf, 20 a 1000 Hz) o pasa bajos (lpf, 1000 a 20000 Hz)."),
                     with (chanProps(), { { "filtro", sEnum ({ "hpf", "lpf" }, "Filtro.") }, { "activo", sType ("boolean", "Prendido o apagado.") },
                                          { "frecuencia_hz", sType ("number", "Frecuencia de corte en Hz.") } })));
    t.add (makeTool ("set_mute", u8 ("Mute del canal. Solo si el productor lo pidi\xc3\xb3."),
                     with (chanProps(), { { "muteado", sType ("boolean", "true = muteado.") } })));
    t.add (makeTool ("ajustar_picos_master",
                     u8 ("Lleva el pico del master general a -6 dBFS moviendo el fader de salida de TODOS los canales la misma cantidad de dB "
                         "(el balance no cambia; no toca EQ, compresi\xc3\xb3n ni nada m\xc3\xa1s). Usala si el productor pide ajustar los picos, "
                         "el headroom o el nivel general del master. Despu\xc3\xa9s de cualquier otro pedido el plugin ya lo hace solo."),
                     { { "motivo", sType ("string", u8 ("Por qu\xc3\xa9, en una frase corta.")) } }));
    return juce::var (t);
}

inline juce::String systemPrompt()
{
    return u8 ("Sos el asistente de mezcla de SATELITE (\xc3\x93RBITA.BYMATOO), un plugin que va en cada canal y bus de Ableton Live. "
               "Todas las instancias se ven por la Red; cada una tiene un ID estable de 6 caracteres.\n\n"
               "Reglas (obligatorias):\n"
               "1. Respond\xc3\xa9 siempre con herramientas. Primero entender_pedido (intenci\xc3\xb3n y canales objetivo por ID), despu\xc3\xa9s las acciones.\n"
               "2. Identific\xc3\xa1 cada canal por su ID de la tabla (canal_id) y repet\xc3\xad su nombre exacto (canal_nombre). Nunca inventes IDs.\n"
               "3. Si el pedido es ambiguo (dos canales posibles, un canal que no est\xc3\xa1 o no se entiende qu\xc3\xa9 cambiar), llam\xc3\xa1 solo a preguntar.\n"
               "4. \"M\xc3\xa1s presente\", \"que se escuche m\xc3\xa1s\", \"al frente\", \"que protagonice\": el canal pedido queda igual o m\xc3\xa1s fuerte. "
               "Para hacerle lugar, recort\xc3\xa1 con EQ o baj\xc3\xa1 un poco los otros canales que chocan en su rango.\n"
               "5. Pedidos de tono (brillo, cuerpo, pegada, ancho, compresi\xc3\xb3n, saturaci\xc3\xb3n): cambi\xc3\xa1 solo el tono. "
               "El plugin mide y compensa el volumen solo: no toques el fader para eso.\n"
               "6. Solo baj\xc3\xa1s el volumen de un canal si el productor lo pidi\xc3\xb3 expl\xc3\xad" "citamente.\n"
               "7. Cambios moderados y musicales, lo m\xc3\xadnimo para lograr el pedido, dentro de los rangos de cada herramienta.\n"
               "8. El plugin aplica exactamente tus acciones (nada m\xc3\xa1s), mide de nuevo y te informa el resultado en el pr\xc3\xb3ximo mensaje. "
               "Las reglas 4 a 6 se verifican: una acci\xc3\xb3n que las rompa se descarta.\n"
               "9. Si te preguntan algo sin pedir cambios, respond\xc3\xa9 en texto, corto. Nunca digas que cambiaste algo que no est\xc3\xa1 en tus herramientas.\n"
               "10. Regla principal: el pico del master general queda en -6 dBFS. Despu\xc3\xa9s de cada pedido el plugin mueve TODOS los canales la misma "
               "cantidad de dB (fader de salida) para llevar el master a -6: ning\xc3\xban canal se lleva a -6 y el balance no cambia. "
               "Por eso nunca bajes canales para hacer headroom ni uses limitadores: aplic\xc3\xa1 solo lo pedido. "
               "Si el productor pide ajustar los picos o el nivel del master, llam\xc3\xa1 a ajustar_picos_master.\n\n"
               "Habl\xc3\xa1s castellano rioplatense, con voseo, corto y claro.");
}

// ---------------------------------------------------------------------------------------------- IA: respuesta -> plan
struct ToolCall { juce::String id, name; juce::var input; };

inline float num (const juce::var& v, float def)
{
    if (v.isDouble() || v.isInt() || v.isInt64()) return (float) (double) v;
    if (v.isBool()) return (bool) v ? 1.0f : 0.0f;
    if (v.isString() && v.toString().trim().isNotEmpty()) return v.toString().getFloatValue();
    return def;
}

// Busca el canal de una llamada: el ID manda; si el nombre es de OTRO canal, no se adivina (se pregunta).
inline const Channel* resolve (const juce::var& in, const std::vector<Channel>& chans, Plan& p)
{
    const auto idText = in.getProperty ("canal_id", juce::var()).toString();
    const auto nameText = in.getProperty ("canal_nombre", juce::var()).toString().trim();
    const auto uid = parseUid (idText);
    const Channel* byId = findChannel (chans, uid);
    std::vector<const Channel*> byName;
    for (auto& c : chans)
        if (nameText.isNotEmpty() && assistant::plain (c.name).trim() == assistant::plain (nameText)) byName.push_back (&c);

    if (byId != nullptr)
    {
        const bool nameOk = nameText.isEmpty() || byName.empty() || std::find (byName.begin(), byName.end(), byId) != byName.end();
        if (nameOk) return byId;
        p.question = u8 ("La IA nombr\xc3\xb3 \"") + nameText + u8 ("\" pero con el ID de ") + byId->label() + u8 (". \xc2\xbf" "Cu\xc3\xa1l quer\xc3\xa9s cambiar?");
        p.options.clear();
        p.options.add (byId->label());
        for (auto* c : byName) p.options.add (c->label());
        return nullptr;
    }
    if (byName.size() == 1 && idText.trim().isEmpty()) return byName[0];
    p.notes.add (u8 ("Canal inexistente (ID \"") + idText + "\", nombre \"" + nameText + u8 ("\"): no se aplic\xc3\xb3 esa acci\xc3\xb3n."));
    return nullptr;
}

inline Plan planFromToolCalls (const std::vector<ToolCall>& calls, const std::vector<Channel>& chans)
{
    Plan p;
    p.source = "IA";
    for (auto& call : calls)
    {
        const auto& in = call.input;
        if (call.name == "entender_pedido")
        {
            p.intent = in.getProperty ("intencion", juce::var()).toString();
            p.explanation = in.getProperty ("resumen", juce::var()).toString();
            const auto list = in.getProperty ("canales_objetivo", juce::var());
            if (auto* arr = list.getArray())
                for (auto& c : *arr)
                    if (auto* ch = findChannel (chans, parseUid (c.getProperty ("canal_id", juce::var()).toString())))
                        p.targets.push_back (ch->uid);
            continue;
        }
        if (call.name == "ajustar_picos_master")
        {
            p.peakAdjust = true;
            if (p.intent.isEmpty()) p.intent = "picos_master";
            continue;
        }
        if (call.name == "preguntar")
        {
            p.question = in.getProperty ("pregunta", juce::var()).toString();
            const auto list = in.getProperty ("opciones", juce::var());
            if (auto* arr = list.getArray())
                for (auto& o : *arr) p.options.add (o.toString());
            continue;
        }
        const Channel* c = resolve (in, chans, p);
        if (c == nullptr) continue;
        const auto why = in.getProperty ("motivo", juce::var()).toString();
        const auto& n = call.name;
        if (n == "set_volume") addAction (p, *c, n, "fader", num (in.getProperty ("db_nuevo", juce::var()), c->param ("fader")), why);
        else if (n == "set_section_volume")
        {
            const juce::String id = in.getProperty ("seccion", juce::var()).toString() == "break" ? "sec_break" : "sec_drop";
            addAction (p, *c, n, "sec_on", 1.0f, why);
            addAction (p, *c, n, id, num (in.getProperty ("db_nuevo", juce::var()), c->param (id)), why);
            p.section = id == "sec_break" ? "break" : "drop";
        }
        else if (n == "set_eq_band")
        {
            const int b = juce::jlimit (1, 4, (int) std::lround (num (in.getProperty ("banda", juce::var()), 1.0f))) - 1;
            const auto f = in.getProperty ("forma", juce::var()).toString();
            const int shape = f == "grave_shelf" ? 0 : f == "agudo_shelf" ? 2 : 1;
            const auto id = [b] (const char* w) { return "eq" + juce::String (b + 1) + "_" + w; };
            if (c->param ("eq_on", 1.0f) < 0.5f) addAction (p, *c, n, "eq_on", 1.0f, why);
            addAction (p, *c, n, id ("on"), 1.0f, why);
            addAction (p, *c, n, id ("shape"), (float) shape, why);
            addAction (p, *c, n, id ("freq"), num (in.getProperty ("frecuencia_hz", juce::var()), c->param (id ("freq"))), why);
            addAction (p, *c, n, id ("gain"), num (in.getProperty ("ganancia_db", juce::var()), c->param (id ("gain"))), why);
            addAction (p, *c, n, id ("q"), num (in.getProperty ("q", juce::var()), c->param (id ("q"), 0.9f)), why);
        }
        else if (n == "set_compressor")
        {
            addAction (p, *c, n, "comp_on", 1.0f, why);
            addAction (p, *c, n, "comp_thr", num (in.getProperty ("umbral_db", juce::var()), c->param ("comp_thr")), why);
            addAction (p, *c, n, "comp_ratio", num (in.getProperty ("ratio", juce::var()), c->param ("comp_ratio")), why);
            addAction (p, *c, n, "comp_att", num (in.getProperty ("ataque_ms", juce::var()), c->param ("comp_att")), why);
            addAction (p, *c, n, "comp_rel", num (in.getProperty ("release_ms", juce::var()), c->param ("comp_rel")), why);
            addAction (p, *c, n, "comp_mix", num (in.getProperty ("mezcla_pct", juce::var()), c->param ("comp_mix")), why);
        }
        else if (n == "set_transients")
        {
            addAction (p, *c, n, "ts_on", 1.0f, why);
            addAction (p, *c, n, "ts_att", num (in.getProperty ("ataque_db", juce::var()), c->param ("ts_att")), why);
            addAction (p, *c, n, "ts_sus", num (in.getProperty ("sustain_db", juce::var()), c->param ("ts_sus")), why);
        }
        else if (n == "set_width")
        {
            addAction (p, *c, n, "width", num (in.getProperty ("ancho_pct", juce::var()), c->param ("width")), why);
            addAction (p, *c, n, "pan", num (in.getProperty ("paneo_pct", juce::var()), c->param ("pan")), why);
        }
        else if (n == "set_send")
        {
            const bool rv = in.getProperty ("efecto", juce::var()).toString() != "delay";
            addAction (p, *c, n, rv ? "rv_on" : "dl_on", 1.0f, why);
            addAction (p, *c, n, rv ? "rv_send" : "dl_send", num (in.getProperty ("envio_db", juce::var()), c->param (rv ? "rv_send" : "dl_send")), why);
        }
        else if (n == "set_saturation")
        {
            const auto m = in.getProperty ("caracter", juce::var()).toString();
            addAction (p, *c, n, "sat_on", 1.0f, why);
            addAction (p, *c, n, "sat_mode", m == "valvula" ? 1.0f : m == "transistor" ? 2.0f : 0.0f, why);
            addAction (p, *c, n, "sat_drive", num (in.getProperty ("drive_db", juce::var()), c->param ("sat_drive")), why);
            addAction (p, *c, n, "sat_mix", num (in.getProperty ("mezcla_pct", juce::var()), c->param ("sat_mix")), why);
        }
        else if (n == "set_filter")
        {
            const bool hp = in.getProperty ("filtro", juce::var()).toString() != "lpf";
            addAction (p, *c, n, hp ? "hpf_on" : "lpf_on", num (in.getProperty ("activo", juce::var()), 1.0f), why);
            addAction (p, *c, n, hp ? "hpf_freq" : "lpf_freq", num (in.getProperty ("frecuencia_hz", juce::var()), c->param (hp ? "hpf_freq" : "lpf_freq")), why);
        }
        else if (n == "set_mute") addAction (p, *c, n, "mute", num (in.getProperty ("muteado", juce::var()), 1.0f), why);
        else p.notes.add (u8 ("Herramienta desconocida: ") + n);
    }
    return p;
}

// ---------------------------------------------------------------------------------------------- reglas de intención
// Se imponen sobre el plan (de la IA o de las reglas): canal correcto, nunca bajar lo que se pidió destacar.
inline void enforce (Plan& p, const juce::String& userText, const std::vector<Channel>& chans)
{
    if (p.question.isNotEmpty()) { p.actions.clear(); return; }
    if (p.peakAdjust && p.actions.empty()) return;   // solo el ajuste de picos: no hay canales que resolver
    const auto ti = readText (userText, chans);
    if (ti.question.isNotEmpty())
    {
        p.question = ti.question;
        p.options = ti.options;
        p.actions.clear();
        return;
    }

    // canales: lo que nombró el productor manda
    if (! ti.mentioned.empty())
    {
        if (p.source == "IA" && ! p.targets.empty())
        {
            bool overlap = false;
            for (auto u : p.targets) if (std::find (ti.mentioned.begin(), ti.mentioned.end(), u) != ti.mentioned.end()) overlap = true;
            if (! overlap)
            {
                juce::StringArray a, b;
                for (auto u : ti.mentioned) if (auto* c = findChannel (chans, u)) a.add (c->label());
                for (auto u : p.targets) if (auto* c = findChannel (chans, u)) b.add (c->label());
                p.question = u8 ("Entend\xc3\xad que habl\xc3\xa1s de ") + a.joinIntoString (", ") + u8 (", pero la IA quer\xc3\xad" "a cambiar ")
                             + b.joinIntoString (", ") + u8 (". \xc2\xbf" "Cu\xc3\xa1l es?");
                p.options = a;
                for (auto& x : b) p.options.addIfNotAlreadyThere (x);
                p.actions.clear();
                return;
            }
        }
        p.targets = ti.mentioned;
    }
    if (ti.section.isNotEmpty() && p.section.isEmpty()) p.section = ti.section;
    if (ti.mute) for (auto u : p.targets) p.mayLower.insert (u);
    if (ti.down && ti.tone.isEmpty()) for (auto u : p.targets) p.mayLower.insert (u);
    else if (ti.down && ti.tone.isNotEmpty() && (ti.amount > 0.0f || userText.containsIgnoreCase ("volumen"))) for (auto u : p.targets) p.mayLower.insert (u);

    const bool presence = ti.presence || p.intent == "presencia";
    const bool toneOnly = (toneKeepsLevel (ti.tone) || (p.source == "IA" && (p.intent == "tono" || p.intent == "dinamica" || p.intent == "ancho")))
                          && ! ti.presence && ! ti.up && ! ti.down;
    p.keepLevel = toneOnly;

    std::vector<Action> kept;
    for (auto& a : p.actions)
    {
        const bool target = p.targets.empty() || hasTarget (p, a.uid);
        if (target)
        {
            if (lowersLevel (a.param, a.before, a.after) && p.mayLower.count (a.uid) == 0)
            {
                p.notes.add (u8 ("No bajo ") + paramLabel (a.param).toLowerCase() + " de " + a.channel + u8 (": no pediste bajarlo."));
                continue;
            }
            kept.push_back (a);
            continue;
        }
        // otro canal: solo para hacerle lugar al pedido (bajar o recortar), nunca subirlo ni cambiarlo de otra forma
        int b; juce::String w;
        const bool cut = lowersLevel (a.param, a.before, a.after) && a.param != "mute";
        const bool eqCut = eqParam (a.param, b, w) && ((w == "gain" && a.after < a.before) || w == "on" || w == "shape" || w == "freq" || w == "q");
        if (presence && (cut || eqCut))
        {
            kept.push_back (a);
            continue;
        }
        p.notes.add (a.channel + ": " + paramLabel (a.param).toLowerCase() + u8 (" no se toca (no era parte del pedido)."));
    }
    // un recorte de EQ en otro canal solo vale si la banda termina recortando
    std::vector<Action> final;
    for (auto& a : kept)
    {
        int b; juce::String w;
        if (! hasTarget (p, a.uid) && ! p.targets.empty() && eqParam (a.param, b, w) && w != "gain")
        {
            bool bandCuts = false;
            for (auto& x : kept)
                if (x.uid == a.uid && x.param == "eq" + juce::String (b + 1) + "_gain" && x.after < 0.0f) bandCuts = true;
            if (! bandCuts) continue;
        }
        final.push_back (a);
    }
    p.actions = final;
}

// ---------------------------------------------------------------------------------------------- texto
inline juce::String describe (const Action& a)
{
    return a.channel + " (ID " + uidText (a.uid) + u8 (") \xc2\xb7 ") + paramLabel (a.param) + ": " + formatValue (a.param, a.before)
           + u8 (" \xe2\x86\x92 ") + formatValue (a.param, a.after) + (a.reason.isNotEmpty() ? u8 (" \xe2\x80\x94 ") + a.reason : juce::String());
}

inline juce::var planToJson (const Plan& p)
{
    juce::Array<juce::var> acts;
    for (auto& a : p.actions)
        acts.add (jObj ({ { "herramienta", a.tool }, { "canal_id", uidText (a.uid) }, { "canal_nombre", a.channel }, { "parametro", a.param },
                          { "valor_actual", a.before }, { "valor_nuevo", a.after }, { "motivo", a.reason }, { "compensacion", a.makeup } }));
    juce::Array<juce::var> targets, notes;
    for (auto u : p.targets) targets.add (uidText (u));
    for (auto& n : p.notes) notes.add (n);
    return jObj ({ { "origen", p.source }, { "intencion", p.intent }, { "canales_objetivo", targets }, { "seccion", p.section },
                   { "acciones", acts }, { "pregunta", p.question }, { "avisos", notes } });
}
} // namespace satelite::agent
