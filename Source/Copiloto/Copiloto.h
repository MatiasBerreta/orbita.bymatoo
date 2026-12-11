#pragma once

// COPILOTO · motor de la charla. Vive en el hilo de mensajes; el pedido HTTP corre en un hilo aparte.
// El plugin le da un Host (contexto, catálogo, aplicar, deshacer) y el motor hace el resto.

#include <juce_events/juce_events.h>
#include <functional>
#include <memory>
#include <mutex>
#include "CopilotoCore.h"

namespace orbita::copiloto
{
struct Line
{
    enum Kind { user, assistant, info, error };
    Kind kind = info;
    juce::String text;
    std::vector<Applied> changes;
    std::vector<Rejected> rejected;
    bool undone = false;
    int id = 0;                    // número de línea (para actualizarla después, por ejemplo con la verificación)
    juce::uint32 tag = 0;          // pedido al que pertenece (para deshacerlo completo)
    bool awaitingApproval = false; // plan mostrado, esperando el OK del productor
    bool applied = true;           // los cambios de la línea están aplicados
    juce::StringArray details;     // verificación: mediciones antes y después
};

// Resultado de un manejador propio del plugin: la línea a mostrar y un resultado por cada llamada a herramienta
struct Handled
{
    Line line;
    std::vector<std::pair<juce::String, juce::String>> results;   // (tool_use_id, texto)
};

// Lo que cada plugin le da al copiloto (todo se llama en el hilo de mensajes)
struct Host
{
    juce::String role;                                                       // qué plugin es y qué controla (system prompt)
    std::function<juce::String()> context;                                   // análisis y mediciones actuales
    std::function<std::vector<ParamInfo>()> catalog;                         // parámetros permitidos, con valores actuales
    std::function<bool (const std::vector<Applied>&, const juce::String&)> apply;   // aplica guardando foto para deshacer
    std::function<bool()> undo;                                              // deshace el último cambio del copiloto
    std::function<void (int lineId)> applied;                                // opcional: se aplicó la línea lineId (para verificarla)

    // Opcional: el plugin maneja sus propias herramientas (en vez de aplicar_cambios)
    juce::String system;                                                     // system prompt propio
    std::function<juce::var()> tools;                                        // definiciones de herramientas
    std::function<Handled (const Reply&, const juce::String& text, int lineId)> handle;   // respuesta de la API -> línea
    std::function<Handled (const juce::String& text, int lineId)> offline;   // sin API key: reglas locales
    std::function<void (bool approve)> decide;                               // OK / cancelar del plan pendiente
    std::function<bool (juce::uint32 tag)> undoTag;                          // deshace un pedido completo
};

//==============================================================================
// Conexión cancelable (al cerrar el plugin no se espera a la API)
struct Connection
{
    std::mutex m;
    juce::WebInputStream* current = nullptr;
    std::atomic<bool> cancelled { false };

    void cancel()
    {
        cancelled = true;
        std::lock_guard<std::mutex> lk (m);
        if (current != nullptr) current->cancel();
    }
};

// Transporte: devuelve el status HTTP (0 = sin conexión). Reemplazable en los tests.
using Transport = std::function<int (const Settings&, const juce::String&, juce::String&, Connection&)>;

inline int httpsTransport (const Settings& s, const juce::String& body, juce::String& response, Connection& conn)
{
    const juce::String headers = "Content-Type: application/json\r\n"
                                 "x-api-key: " + s.apiKey.trim() + "\r\n"
                                 "anthropic-version: 2026-10-21\r\n"
                                 "anthropic-beta: server-side-fallback-2026-07-01";
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        if (conn.cancelled) return 0;
        juce::URL url = juce::URL ("https://api.anthropic.com/v1/messages").withPOSTData (body);
        juce::WebInputStream w (url, true);
        w.withExtraHeaders (headers).withConnectionTimeout (180000);
        {
            std::lock_guard<std::mutex> lk (conn.m);
            if (conn.cancelled) return 0;
            conn.current = &w;
        }
        const bool connected = w.connect (nullptr);
        const int status = connected ? w.getStatusCode() : 0;
        response = connected ? w.readEntireStreamAsString() : juce::String();
        const auto retryAfter = w.getResponseHeaders()["retry-after"].getIntValue();
        {
            std::lock_guard<std::mutex> lk (conn.m);
            conn.current = nullptr;
        }
        const bool retry = status == 429 || status == 529 || (status >= 500 && status < 600);
        if (! retry || attempt == 2) return status;
        const int waitMs = juce::jlimit (1000, 20000, retryAfter > 0 ? retryAfter * 1000 : 2000 << attempt);
        for (int t = 0; t < waitMs && ! conn.cancelled; t += 100) juce::Thread::sleep (100);
    }
    return 0;
}

//==============================================================================
class Engine
{
public:
    explicit Engine (Host h, Transport t = httpsTransport) : host (std::move (h)), transport (std::move (t))
    {
        settings = Settings::load();
    }

    ~Engine()
    {
        alive->store (false);
        conn->cancel();
        pool.removeAllJobs (true, 5000);
    }

    // ----------------------------------------------------------------- configuración
    const Settings& getSettings() const { return settings; }
    bool saveSettings (const Settings& s)
    {
        settings = s;
        const bool ok = s.save();
        add ({ Line::info, ok ? utf ("Configuraci\xc3\xb3n guardada.") : utf ("No se pudo guardar la configuraci\xc3\xb3n.") });
        return ok;
    }
    void setSettingsForTest (const Settings& s) { settings = s; }
    void setTransport (Transport t) { if (! busy) transport = std::move (t); }

    // ----------------------------------------------------------------- charla
    bool isBusy() const { return busy; }
    const std::vector<Line>& getLines() const { return lines; }
    std::function<void()> onChange;

    void send (const juce::String& rawText)
    {
        const auto text = rawText.trim();
        if (text.isEmpty() || busy) return;
        if (hasPendingApproval()) decide (false);   // un pedido nuevo cancela el plan sin confirmar
        if (! settings.hasKey())
        {
            if (host.offline)   // sin key: reglas locales, sin red
            {
                add ({ Line::user, text });
                auto h = host.offline (text, lineCounter + 1);
                add (std::move (h.line));
                return;
            }
            add ({ Line::info, utf ("Para usar COPILOTO carg\xc3\xa1 tu API key de Claude en CONFIGURAR. "
                                    "Es opcional: todo lo dem\xc3\xa1s del plugin funciona sin key y sin internet.") });
            return;
        }
        if (history.size() > kMaxHistory)
        {
            newChat();
            add ({ Line::info, utf ("La charla era muy larga: empiezo una nueva (los cambios hechos siguen ah\xc3\xad).") });
        }
        add ({ Line::user, text });

        const auto cat = host.catalog ? host.catalog() : std::vector<ParamInfo>();
        juce::String ctx = "<contexto>\n";
        if (host.context) ctx << host.context().trimEnd() << "\n\n";
        const auto hash = definitionsHash (cat);
        if (! cat.empty())
        {
            if (hash != sentDefinitions)
                ctx << utf ("Definiciones de par\xc3\xa1metros (id | nombre | rango o opciones | paso m\xc3\xa1ximo por pedido):\n") << definitionsText (cat) << "\n";
            ctx << utf ("Valores actuales (solo los que no est\xc3\xa1n en su valor por defecto):\n") << valuesText (cat) << "\n";
        }
        ctx << "</contexto>\n\n";
        if (pendingNote.isNotEmpty()) ctx << pendingNote << "\n";
        ctx << "Pedido: " << text;

        juce::Array<juce::var> content;
        for (auto& r : pendingResults)
            content.add (toolResultBlock (r.first, r.second, pendingToolError));
        content.add (textBlock (ctx));

        auto msgs = history;
        msgs.add (message ("user", content));
        const auto body = buildRequestBody (settings, host.system.isNotEmpty() ? host.system : systemPrompt (host.role), msgs,
                                            host.tools ? host.tools() : juce::var());
        currentText = text;

        busy = true;
        notify();
        auto a = alive;
        auto c = conn;
        auto tr = transport;
        auto st = settings;
        pool.addJob ([this, a, c, tr, st, body, msgs, hash]
        {
            juce::String resp;
            const int status = tr (st, body, resp, *c);
            auto reply = parseReply (status, resp);
            if (c->cancelled) return;
            juce::MessageManager::callAsync ([this, a, reply, msgs, hash]
            {
                if (a->load()) finish (reply, msgs, hash);
            });
        });
    }

    // Deshace el último pedido aplicado del copiloto (completo)
    bool undo()
    {
        if (busy || ! (host.undo || host.undoTag)) return false;
        for (auto it = lines.rbegin(); it != lines.rend(); ++it)
            if (! it->changes.empty() && ! it->undone && it->applied)
            {
                const bool ok = (it->tag != 0 && host.undoTag) ? host.undoTag (it->tag) : (host.undo && host.undo());
                if (! ok) return false;
                it->undone = true;
                pendingNote << utf ("(El productor deshizo el \xc3\xbaltimo cambio que aplicaste.)\n");
                add ({ Line::info, utf ("Deshecho: los par\xc3\xa1metros volvieron a como estaban.") });
                return true;
            }
        return false;
    }

    bool canUndo() const
    {
        for (auto it = lines.rbegin(); it != lines.rend(); ++it)
            if (! it->changes.empty() && ! it->undone && it->applied) return true;
        return false;
    }

    // Plan esperando el OK del productor (modo "confirmar antes de aplicar")
    bool hasPendingApproval() const
    {
        for (auto& l : lines) if (l.awaitingApproval) return true;
        return false;
    }

    void decide (bool approve)
    {
        for (auto it = lines.rbegin(); it != lines.rend(); ++it)
            if (it->awaitingApproval)
            {
                it->awaitingApproval = false;
                it->applied = approve;
                if (! approve) it->details.add (utf ("Cancelado: no se aplic\xc3\xb3 nada."));
                if (host.decide) host.decide (approve);
                pendingNote << (approve ? utf ("(El productor aprob\xc3\xb3 el plan.)\n") : utf ("(El productor cancel\xc3\xb3 el plan: no se aplic\xc3\xb3.)\n"));
                notify();
                return;
            }
    }

    // Cambia una línea ya mostrada (por ejemplo, con el resultado de la verificación)
    bool updateLine (int lineId, const std::function<void (Line&)>& f)
    {
        for (auto& l : lines)
            if (l.id == lineId) { f (l); notify(); return true; }
        return false;
    }

    // Aviso del plugin en la charla (por ejemplo, el ajuste de picos del master)
    void postInfo (const juce::String& s) { Line l; l.kind = Line::info; l.text = s; l.applied = false; add (std::move (l)); }

    // Nota para el próximo pedido a la API (resultado de una verificación, por ejemplo)
    void addNote (const juce::String& s) { pendingNote << s.trimEnd() << "\n"; }

    // Línea propia del plugin en el chat (aviso o error)
    void post (Line::Kind kind, const juce::String& text) { add ({ kind, text }); }

    void newChat()
    {
        history.clear();
        pendingResults.clear();
        pendingNote.clear();
        sentDefinitions = 0;
        lines.clear();
        notify();
    }

   #if JUCE_MODAL_LOOPS_PERMITTED
    // Para los tests: espera el pedido en curso
    bool waitIdle (int timeoutMs)
    {
        const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
        while (busy && juce::Time::getMillisecondCounter() < end)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        return ! busy;
    }
   #endif

    static constexpr int kMaxHistory = 40;   // mensajes (unos 20 pedidos)

private:
    void add (Line l) { l.id = ++lineCounter; lines.push_back (std::move (l)); notify(); }
    void notify() { if (onChange) onChange(); }

    void finish (const Reply& reply, const juce::Array<juce::var>& msgs, juce::int64 hash)
    {
        busy = false;
        if (! reply.ok)
        {
            // la charla queda como estaba: el próximo pedido reintenta con el mismo historial
            add ({ Line::error, reply.error });
            return;
        }
        history = msgs;
        juce::Array<juce::var> content;
        if (auto* arr = reply.assistantContent.getArray()) content = *arr;
        history.add (message ("assistant", content));
        sentDefinitions = hash;
        pendingResults.clear();
        pendingToolError = false;
        pendingNote.clear();

        if (host.handle)
        {
            auto h = host.handle (reply, currentText, lineCounter + 1);
            for (auto& tu : reply.toolUses)   // la API exige un resultado por cada llamada
            {
                bool has = false;
                for (auto& r : h.results) if (r.first == tu.id) has = true;
                if (! has) h.results.push_back ({ tu.id, "Sin resultado." });
            }
            pendingResults = h.results;
            add (std::move (h.line));
            return;
        }

        if (reply.toolUseId.isEmpty())
        {
            add ({ Line::assistant, reply.text.isNotEmpty() ? reply.text : juce::String ("(sin respuesta)") });
            return;
        }

        const auto cat = host.catalog ? host.catalog() : std::vector<ParamInfo>();
        auto v = validate (reply.changes, cat);
        bool ok = true;
        if (! v.applied.empty())
            ok = host.apply && host.apply (v.applied, "COPILOTO: " + (reply.explanation.isNotEmpty() ? reply.explanation.upToFirstOccurrenceOf ("\n", false, false).substring (0, 60) : juce::String ("cambios")));
        pendingResults.push_back ({ reply.toolUseId, ok ? toolResultText (v, cat) : juce::String ("No se pudo aplicar ninguno de los cambios.") });
        pendingToolError = ! ok;

        Line l { Line::assistant, {} };
        l.text = reply.explanation;
        if (reply.text.isNotEmpty()) l.text << (l.text.isNotEmpty() ? "\n" : "") << reply.text;
        if (ok) l.changes = v.applied;
        l.rejected = v.rejected;
        if (! ok) l.text << utf ("\n(No se pudieron aplicar los cambios.)");
        const bool verify = ok && ! l.changes.empty() && host.applied;
        add (std::move (l));
        if (verify) host.applied (lineCounter);
    }

    Host host;
    Transport transport;
    Settings settings;
    juce::Array<juce::var> history;
    std::vector<std::pair<juce::String, juce::String>> pendingResults;   // (tool_use_id, resultado) para el próximo pedido
    juce::String pendingNote, currentText;
    bool pendingToolError = false;
    int lineCounter = 0;
    juce::int64 sentDefinitions = 0;
    std::vector<Line> lines;
    bool busy = false;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    std::shared_ptr<Connection> conn = std::make_shared<Connection>();
    juce::ThreadPool pool { 1 };
};
} // namespace orbita::copiloto
