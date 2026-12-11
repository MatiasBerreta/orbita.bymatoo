#pragma once

// COPILOTO · núcleo (Etapa 3). Solo juce_core: sin audio, sin interfaz, sin red.
//   - Settings: API key y modelo, guardados en la carpeta del usuario (nunca en el proyecto de Ableton).
//   - Catálogo de parámetros que la IA puede tocar, con rango seguro y paso máximo.
//   - Armado del pedido a la API de Claude (Messages API, herramienta "aplicar_cambios").
//   - Lectura de la respuesta y validación de cada cambio (límites de seguridad).
// La IA decide parámetros: nunca toca el audio. Todo esto corre fuera del hilo de audio.

#include <juce_core/juce_core.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace orbita::copiloto
{
inline juce::String utf (const char* s) { return juce::String::fromUTF8 (s); }

//==============================================================================
struct Settings
{
    juce::String apiKey;
    juce::String model { "claude-opus-5-5" };
    juce::String effort { "medium" };   // low / medium / high
    bool confirm = false;                // mostrar el plan y esperar el OK antes de aplicar

    static juce::File file()
    {
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                   .getChildFile ("ORBITA").getChildFile ("copiloto.json");
    }

    static Settings load()
    {
        Settings s;
        const auto f = file();
        if (f.existsAsFile())
        {
            const auto v = juce::JSON::parse (f.loadFileAsString());
            if (auto* o = v.getDynamicObject())
            {
                s.apiKey = o->getProperty ("api_key").toString().trim();
                if (o->hasProperty ("model"))  s.model  = o->getProperty ("model").toString();
                if (o->hasProperty ("effort")) s.effort = o->getProperty ("effort").toString();
                if (o->hasProperty ("confirmar")) s.confirm = (bool) o->getProperty ("confirmar");
            }
        }
        if (s.apiKey.isEmpty())
            s.apiKey = juce::SystemStats::getEnvironmentVariable ("ANTHROPIC_API_KEY", {}).trim();
        return s;
    }

    bool save() const
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("api_key", apiKey.trim());
        o->setProperty ("model", model);
        o->setProperty ("effort", effort);
        o->setProperty ("confirmar", confirm);
        const auto f = file();
        f.getParentDirectory().createDirectory();
        return f.replaceWithText (juce::JSON::toString (juce::var (o)));
    }

    bool hasKey() const { return apiKey.trim().isNotEmpty(); }

    // "sk-ant-...abcd" para mostrar sin exponer la key
    juce::String maskedKey() const
    {
        const auto k = apiKey.trim();
        if (k.length() < 12) return k.isEmpty() ? juce::String() : juce::String ("****");
        return k.substring (0, 7) + "..." + k.getLastCharacters (4);
    }
};

//==============================================================================
// Un parámetro que la IA puede mover. "target" es la instancia ("" = este plugin).
struct ParamInfo
{
    juce::String target, id, name, unit;
    float min = 0.0f, max = 1.0f;   // rango permitido para la IA (puede ser más chico que el del parámetro)
    float value = 0.0f;             // valor actual
    float maxStep = 0.0f;           // cambio máximo por pedido (0 = sin límite de paso)
    bool isChoice = false;          // elección o interruptor: valores enteros
    juce::StringArray choices;      // nombres de cada opción (índice = valor)
    float defaultValue = std::numeric_limits<float>::quiet_NaN();   // los valores en su default no se mandan
};

struct Change  { juce::String target, id; float value = 0.0f; juce::String reason; };

struct Applied
{
    juce::String target, id, name, unit, reason;
    float before = 0.0f, after = 0.0f;
    bool limited = false;   // se recortó por seguridad
    juce::String beforeText, afterText;   // con unidades o nombre de la opción
};

struct Rejected { juce::String target, id, why; };

struct Validation
{
    std::vector<Applied> applied;
    std::vector<Rejected> rejected;
};

constexpr int kMaxChangesPerRequest = 40;

inline juce::String formatValue (const ParamInfo& p, float v)
{
    if (p.isChoice)
    {
        const int i = (int) std::lround (v);
        if (juce::isPositiveAndBelow (i, p.choices.size())) return p.choices[i];
        return juce::String (i);
    }
    const float a = std::fabs (v);
    const int dec = a >= 100.0f ? 0 : (a >= 10.0f ? 1 : 2);
    return juce::String (v, dec) + (p.unit.isNotEmpty() ? " " + p.unit : juce::String());
}

// Límites de seguridad: solo parámetros del catálogo, dentro del rango permitido y con paso máximo.
// Un cambio que no mueve nada no se aplica.
inline Validation validate (const std::vector<Change>& changes, const std::vector<ParamInfo>& catalog)
{
    Validation out;
    int count = 0;
    for (auto& c : changes)
    {
        const ParamInfo* p = nullptr;
        for (auto& q : catalog)
            if (q.id == c.id && q.target.equalsIgnoreCase (c.target)) { p = &q; break; }
        if (p == nullptr && c.target.isEmpty())   // sin instancia: si el id es único, vale
        {
            int n = 0;
            for (auto& q : catalog) if (q.id == c.id) { p = &q; ++n; }
            if (n != 1) p = nullptr;
        }
        if (p == nullptr) { out.rejected.push_back ({ c.target, c.id, utf ("no existe o no est\xc3\xa1 permitido") }); continue; }
        if (! std::isfinite (c.value)) { out.rejected.push_back ({ c.target, c.id, utf ("valor inv\xc3\xa1lido") }); continue; }
        if (++count > kMaxChangesPerRequest) { out.rejected.push_back ({ c.target, c.id, utf ("demasiados cambios en un solo pedido") }); continue; }

        float v = c.value;
        bool limited = false;
        if (p->maxStep > 0.0f)
        {
            const float lo = p->value - p->maxStep, hi = p->value + p->maxStep;
            if (v < lo || v > hi) { v = juce::jlimit (lo, hi, v); limited = true; }
        }
        if (v < p->min || v > p->max) { v = juce::jlimit (p->min, p->max, v); limited = true; }
        if (p->isChoice) v = (float) std::lround (v);
        if (std::fabs (v - p->value) < 1.0e-4f) { if (limited) out.rejected.push_back ({ p->target, p->id, utf ("ya est\xc3\xa1 en el l\xc3\xadmite") }); continue; }

        // el mismo parámetro dos veces: vale el último
        bool merged = false;
        for (auto& a : out.applied)
            if (a.id == p->id && a.target == p->target) { a.after = v; a.afterText = formatValue (*p, v); a.limited = limited; a.reason = c.reason; merged = true; }
        if (! merged)
            out.applied.push_back ({ p->target, p->id, p->name, p->unit, c.reason, p->value, v, limited, formatValue (*p, p->value), formatValue (*p, v) });
    }
    return out;
}

//==============================================================================
// Pedido a la API
inline const char* kToolName = "aplicar_cambios";

inline juce::var toolDefinition()
{
    auto prop = [] (const char* type, const juce::String& desc)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("type", type);
        o->setProperty ("description", desc);
        return juce::var (o);
    };
    auto* change = new juce::DynamicObject();
    change->setProperty ("type", "object");
    change->setProperty ("additionalProperties", false);
    auto* cp = new juce::DynamicObject();
    cp->setProperty ("instancia", prop ("string", utf ("Instancia due\xc3\xb1" "a del par\xc3\xa1metro, exactamente como figura en el cat\xc3\xa1logo (vac\xc3\xado si el cat\xc3\xa1logo no tiene instancias).")));
    cp->setProperty ("parametro", prop ("string", utf ("Id del par\xc3\xa1metro, exactamente como figura en el cat\xc3\xa1logo.")));
    cp->setProperty ("valor", prop ("number", utf ("Valor nuevo, en las unidades del cat\xc3\xa1logo (para opciones, el n\xc3\xbamero de la opci\xc3\xb3n).")));
    cp->setProperty ("motivo", prop ("string", utf ("Por qu\xc3\xa9, en una frase corta en castellano.")));
    change->setProperty ("properties", juce::var (cp));
    change->setProperty ("required", juce::Array<juce::var> { "instancia", "parametro", "valor", "motivo" });

    auto* changes = new juce::DynamicObject();
    changes->setProperty ("type", "array");
    changes->setProperty ("items", juce::var (change));

    auto* props = new juce::DynamicObject();
    props->setProperty ("explicacion", prop ("string", utf ("Qu\xc3\xa9 vas a cambiar y por qu\xc3\xa9, para el productor, en castellano rioplatense y en pocas l\xc3\xadneas.")));
    props->setProperty ("cambios", juce::var (changes));

    auto* schema = new juce::DynamicObject();
    schema->setProperty ("type", "object");
    schema->setProperty ("additionalProperties", false);
    schema->setProperty ("properties", juce::var (props));
    schema->setProperty ("required", juce::Array<juce::var> { "explicacion", "cambios" });

    auto* tool = new juce::DynamicObject();
    tool->setProperty ("name", kToolName);
    tool->setProperty ("description", utf ("Aplica cambios de par\xc3\xa1metros en el plugin. Cada cambio pasa por l\xc3\xadmites de seguridad "
                                           "(rango y paso m\xc3\xa1ximo) y el productor lo puede deshacer con un clic. "
                                           "Usala solo cuando el pedido requiere mover par\xc3\xa1metros."));
    tool->setProperty ("strict", true);
    tool->setProperty ("input_schema", juce::var (schema));
    return juce::var (tool);
}

inline juce::String systemPrompt (const juce::String& pluginRole)
{
    return utf ("Sos COPILOTO, el asistente de la suite de plugins \xc3\x93RBITA.BYMATOO (Ableton Live). ")
        + pluginRole
        + utf ("\n\nC\xc3\xb3mo trabaj\xc3\xa1s:\n"
               "- Habl\xc3\xa1s en castellano rioplatense, con voseo, corto y claro. Sos un ingeniero de mezcla y mastering con criterio.\n"
               "- Cada mensaje del productor trae <contexto> con el an\xc3\xa1lisis actual y el cat\xc3\xa1logo de par\xc3\xa1metros con sus valores. "
               "Bas\xc3\xa1 tus decisiones en esos n\xc3\xbameros; si falta an\xc3\xa1lisis (por ejemplo, nadie apret\xc3\xb3 Analizar), decilo y suger\xc3\xad hacerlo.\n"
               "- Para cambiar algo, llam\xc3\xa1 a la herramienta aplicar_cambios una sola vez con todos los cambios. "
               "Solo pod\xc3\xa9s usar instancias e ids del cat\xc3\xa1logo, dentro de los rangos indicados.\n"
               "- Respet\xc3\xa1 la producci\xc3\xb3n: cambios moderados y musicales, lo m\xc3\xadnimo para lograr el pedido. "
               "Si el pedido podr\xc3\xad" "a romper algo (clipear, aplastar el kick, desfasar los graves), avis\xc3\xa1 y propon\xc3\xa9 una versi\xc3\xb3n segura.\n"
               "- Si te preguntan algo sin pedir cambios, respond\xc3\xa9 sin llamar a la herramienta.\n"
               "- Nunca inventes mediciones que no est\xc3\xa9n en el contexto.\n"
               "- El mensaje que sigue a una llamada a la herramienta trae el resultado (lo aplicado, lo recortado por seguridad y lo rechazado): tenelo en cuenta.");
}

// Catálogo en texto compacto. Las definiciones (nombre, rango, opciones, paso) son fijas: se mandan
// una vez por charla. Los valores cambian: se mandan en cada pedido.
inline juce::String definitionsText (const std::vector<ParamInfo>& catalog)
{
    juce::String s;
    juce::StringArray seen;
    for (auto& p : catalog)
    {
        if (seen.contains (p.id)) continue;
        seen.add (p.id);
        s << p.id << " | " << p.name;
        if (p.isChoice && ! p.choices.isEmpty())
        {
            s << " | opciones ";
            for (int i = 0; i < p.choices.size(); ++i) s << (i ? ", " : "") << i << "=" << p.choices[i];
        }
        else
        {
            s << " | " << juce::String (p.min, 2) << ".." << juce::String (p.max, 2) << (p.unit.isNotEmpty() ? " " + p.unit : juce::String());
            if (p.maxStep > 0.0f) s << utf (" | paso m\xc3\xa1x ") << juce::String (p.maxStep, 2);
        }
        if (std::isfinite (p.defaultValue))
            s << " | por defecto " << (p.isChoice ? juce::String ((int) std::lround (p.defaultValue)) : juce::String (p.defaultValue, 2));
        s << "\n";
    }
    return s;
}

inline juce::String valuesText (const std::vector<ParamInfo>& catalog)
{
    // solo los valores que no están en su default (el resto vale lo que dicen las definiciones)
    juce::String s;
    juce::String lastTarget = "\x01";
    int n = 0;
    auto closeTarget = [&] { if (lastTarget != "\x01") s << (n == 0 ? "todo por defecto\n" : "\n"); };
    for (auto& p : catalog)
    {
        if (p.target != lastTarget)
        {
            closeTarget();
            s << (p.target.isEmpty() ? juce::String ("[este plugin]") : "[instancia: " + p.target + "]") << " ";
            lastTarget = p.target;
            n = 0;
        }
        if (std::isfinite (p.defaultValue) && std::fabs (p.value - p.defaultValue) < 1.0e-4f) continue;
        s << (n++ ? "; " : "") << p.id << "=" << (p.isChoice ? juce::String ((int) std::lround (p.value)) : juce::String (p.value, 2));
    }
    closeTarget();
    return s;
}

// Firma de las definiciones: si cambia (otra instancia, otro rango), se vuelven a mandar
inline juce::int64 definitionsHash (const std::vector<ParamInfo>& catalog)
{
    return (juce::int64) definitionsText (catalog).hashCode64();
}

inline juce::var textBlock (const juce::String& t)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("type", "text");
    o->setProperty ("text", t);
    return juce::var (o);
}

inline juce::var message (const char* role, const juce::Array<juce::var>& content)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("role", role);
    o->setProperty ("content", content);
    return juce::var (o);
}

// tools: herramientas propias del plugin (si no es un arreglo, va la herramienta genérica aplicar_cambios)
inline juce::String buildRequestBody (const Settings& s, const juce::String& system, const juce::Array<juce::var>& messages,
                                      const juce::var& tools = {})
{
    auto* body = new juce::DynamicObject();
    body->setProperty ("model", s.model);
    body->setProperty ("max_tokens", 16000);
    body->setProperty ("system", system);
    if (tools.isArray()) body->setProperty ("tools", tools);
    else body->setProperty ("tools", juce::Array<juce::var> { toolDefinition() });
    auto* tc = new juce::DynamicObject();
    tc->setProperty ("type", "auto");
    body->setProperty ("tool_choice", juce::var (tc));
    auto* oc = new juce::DynamicObject();
    oc->setProperty ("effort", s.effort);
    body->setProperty ("output_config", juce::var (oc));
    // si el modelo declina por un falso positivo de seguridad, la API reintenta con otro modelo
    body->setProperty ("fallbacks", "default");
    auto* cc = new juce::DynamicObject();
    cc->setProperty ("type", "ephemeral");
    body->setProperty ("cache_control", juce::var (cc));
    body->setProperty ("messages", messages);
    return juce::JSON::toString (juce::var (body), true);
}

//==============================================================================
// Respuesta de la API
struct ToolUse { juce::String id, name; juce::var input; };

struct Reply
{
    juce::String raw;               // respuesta cruda de la API (para el log)
    std::vector<ToolUse> toolUses;  // todas las llamadas a herramientas, en orden
    bool ok = false;
    juce::String error;             // para mostrar (si !ok)
    juce::var assistantContent;     // content tal cual (se devuelve igual en el próximo pedido)
    juce::String text;              // texto para el productor
    juce::String toolUseId;         // si llamó a la herramienta
    juce::String explanation;
    std::vector<Change> changes;
    juce::String stopReason;
};

inline juce::String apiErrorMessage (int status, const juce::String& raw)
{
    juce::String detail;
    const auto v = juce::JSON::parse (raw);
    if (auto* o = v.getDynamicObject())
        if (auto* e = o->getProperty ("error").getDynamicObject())
            detail = e->getProperty ("message").toString();

    switch (status)
    {
        case 0:   return utf ("Sin conexi\xc3\xb3n con la API de Claude. Revis\xc3\xa1 internet.");
        case 400: return utf ("La API rechaz\xc3\xb3 el pedido: ") + detail;
        case 401: return utf ("La API key no es v\xc3\xa1lida. Revisala en CONFIGURAR.");
        case 403: return utf ("La API key no tiene permiso para este modelo. ") + detail;
        case 404: return utf ("Modelo no encontrado: revis\xc3\xa1 el modelo en CONFIGURAR.");
        case 413: return utf ("El pedido es demasiado grande.");
        case 429: return utf ("L\xc3\xadmite de uso de la API alcanzado. Prob\xc3\xa1 en un rato.");
        case 529: return utf ("La API est\xc3\xa1 saturada. Prob\xc3\xa1 de nuevo en unos segundos.");
        default:  break;
    }
    return "Error " + juce::String (status) + (detail.isNotEmpty() ? ": " + detail : juce::String());
}

inline Reply parseReply (int status, const juce::String& raw)
{
    Reply r;
    r.raw = raw;
    if (status != 200) { r.error = apiErrorMessage (status, raw); return r; }
    const auto v = juce::JSON::parse (raw);
    auto* o = v.getDynamicObject();
    if (o == nullptr) { r.error = utf ("Respuesta ilegible de la API."); return r; }
    r.stopReason = o->getProperty ("stop_reason").toString();
    r.assistantContent = o->getProperty ("content");
    if (r.stopReason == "refusal")
    {
        r.error = utf ("Claude no quiso responder ese pedido. Prob\xc3\xa1 reformularlo.");
        return r;
    }
    if (auto* arr = r.assistantContent.getArray())
        for (auto& b : *arr)
        {
            const auto type = b["type"].toString();
            if (type == "tool_use")
                r.toolUses.push_back ({ b["id"].toString(), b["name"].toString(), b["input"] });
            if (type == "text")
                r.text << (r.text.isNotEmpty() ? "\n" : "") << b["text"].toString().trim();
            else if (type == "tool_use" && b["name"].toString() == kToolName && r.toolUseId.isEmpty())
            {
                r.toolUseId = b["id"].toString();
                const auto input = b["input"];
                r.explanation = input["explicacion"].toString().trim();
                if (auto* cs = input["cambios"].getArray())
                    for (auto& c : *cs)
                    {
                        const auto& val = c["valor"];
                        const float f = val.isDouble() || val.isInt() || val.isInt64() ? (float) (double) val
                                                                                         : val.toString().getFloatValue();
                        r.changes.push_back ({ c["instancia"].toString().trim(), c["parametro"].toString().trim(), f, c["motivo"].toString().trim() });
                    }
            }
        }
    if (r.stopReason == "max_tokens" && ! r.toolUses.empty() && r.toolUseId.isEmpty())
    {
        r.toolUses.clear();
        r.error = utf ("La respuesta se cort\xc3\xb3 antes de terminar los cambios; no se aplic\xc3\xb3 nada.");
        return r;
    }
    if (r.stopReason == "max_tokens" && r.toolUseId.isEmpty())
    {
        r.error = utf ("La respuesta se cort\xc3\xb3 por largo. Prob\xc3\xa1 con un pedido m\xc3\xa1s concreto.");
        return r;
    }
    if (r.stopReason == "max_tokens" && r.toolUseId.isNotEmpty())
    {
        // la herramienta pudo quedar incompleta: no se aplica nada
        r.changes.clear();
        r.toolUses.clear();
        r.error = utf ("La respuesta se cort\xc3\xb3 antes de terminar los cambios; no se aplic\xc3\xb3 nada.");
        return r;
    }
    r.ok = true;
    return r;
}

// Resultado de la herramienta para el próximo pedido (lo aplicado, lo recortado y lo rechazado)
inline juce::String toolResultText (const Validation& v, const std::vector<ParamInfo>& catalog)
{
    auto find = [&catalog] (const juce::String& t, const juce::String& id) -> const ParamInfo*
    {
        for (auto& p : catalog) if (p.id == id && p.target == t) return &p;
        return nullptr;
    };
    juce::String s;
    if (v.applied.empty()) s << "No se aplicaron cambios.\n";
    for (auto& a : v.applied)
    {
        const auto* p = find (a.target, a.id);
        s << "aplicado " << (a.target.isNotEmpty() ? a.target + "/" : juce::String()) << a.id << ": "
          << (p ? formatValue (*p, a.before) : juce::String (a.before)) << " -> " << (p ? formatValue (*p, a.after) : juce::String (a.after))
          << (a.limited ? utf (" (recortado por los l\xc3\xadmites de seguridad)") : juce::String()) << "\n";
    }
    for (auto& r : v.rejected)
        s << "rechazado " << (r.target.isNotEmpty() ? r.target + "/" : juce::String()) << r.id << ": " << r.why << "\n";
    return s.trimEnd();
}

inline juce::var toolResultBlock (const juce::String& toolUseId, const juce::String& text, bool isError)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("type", "tool_result");
    o->setProperty ("tool_use_id", toolUseId);
    o->setProperty ("content", text);
    if (isError) o->setProperty ("is_error", true);
    return juce::var (o);
}
} // namespace orbita::copiloto
