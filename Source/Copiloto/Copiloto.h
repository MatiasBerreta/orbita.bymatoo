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
};

// Lo que cada plugin le da al copiloto (todo se llama en el hilo de mensajes)
struct Host
{
    juce::String role;                                                       // qué plugin es y qué controla (system prompt)
    std::function<juce::String()> context;                                   // análisis y mediciones actuales
    std::function<std::vector<ParamInfo>()> catalog;                         // parámetros permitidos, con valores actuales
    std::function<bool (const std::vector<Applied>&, const juce::String&)> apply;   // aplica guardando foto para deshacer
    std::function<bool()> undo;                                              // deshace el último cambio del copiloto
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
        if (! settings.hasKey())
        {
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
        if (hash != sentDefinitions)
            ctx << utf ("Definiciones de par\xc3\xa1metros (id | nombre | rango o opciones | paso m\xc3\xa1ximo por pedido):\n") << definitionsText (cat) << "\n";
        ctx << utf ("Valores actuales (solo los que no est\xc3\xa1n en su valor por defecto):\n") << valuesText (cat) << "\n</contexto>\n\n";
        if (pendingNote.isNotEmpty()) ctx << pendingNote << "\n";
        ctx << "Pedido: " << text;

        juce::Array<juce::var> content;
        if (pendingToolUseId.isNotEmpty())
            content.add (toolResultBlock (pendingToolUseId, pendingToolResult, pendingToolError));
        content.add (textBlock (ctx));

        auto msgs = history;
        msgs.add (message ("user", content));
        const auto body = buildRequestBody (settings, systemPrompt (host.role), msgs);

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

    // Deshace el último cambio del copiloto
    bool undo()
    {
        if (busy || ! host.undo) return false;
        for (auto it = lines.rbegin(); it != lines.rend(); ++it)
            if (! it->changes.empty() && ! it->undone)
            {
                if (! host.undo()) return false;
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
            if (! it->changes.empty() && ! it->undone) return true;
        return false;
    }

    void newChat()
    {
        history.clear();
        pendingToolUseId.clear();
        pendingToolResult.clear();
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
    void add (Line l) { lines.push_back (std::move (l)); notify(); }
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
        pendingToolUseId.clear();
        pendingToolResult.clear();
        pendingToolError = false;
        pendingNote.clear();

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
        pendingToolUseId = reply.toolUseId;
        pendingToolResult = ok ? toolResultText (v, cat) : juce::String ("No se pudo aplicar ninguno de los cambios.");
        pendingToolError = ! ok;

        Line l { Line::assistant, {} };
        l.text = reply.explanation;
        if (reply.text.isNotEmpty()) l.text << (l.text.isNotEmpty() ? "\n" : "") << reply.text;
        if (ok) l.changes = v.applied;
        l.rejected = v.rejected;
        if (! ok) l.text << utf ("\n(No se pudieron aplicar los cambios.)");
        add (std::move (l));
    }

    Host host;
    Transport transport;
    Settings settings;
    juce::Array<juce::var> history;
    juce::String pendingToolUseId, pendingToolResult, pendingNote;
    bool pendingToolError = false;
    juce::int64 sentDefinitions = 0;
    std::vector<Line> lines;
    bool busy = false;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    std::shared_ptr<Connection> conn = std::make_shared<Connection>();
    juce::ThreadPool pool { 1 };
};
} // namespace orbita::copiloto
