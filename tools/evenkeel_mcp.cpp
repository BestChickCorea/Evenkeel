// SPDX-License-Identifier: AGPL-3.0-or-later
// evenkeel-mcp - the bridge between an AI app and Evenkeel. The AI app (the Claude desktop app, through the Evenkeel
// extension) starts it and talks MCP to it on standard input and output, one JSON-RPC message a line. It answers
// "initialize" and "tools/list" itself (the actions are in plugin/AiToolDefs.cpp, so the app sees them even before
// Evenkeel is open) and passes each "tools/call" to the Evenkeel open on this computer (plugin/AiServer.cpp), on
// 127.0.0.1. Nothing here touches the network beyond this computer.
#include <juce_core/juce_core.h>
#include "../plugin/AiToolDefs.h"
#include <iostream>
#include <string>

using namespace juce;

namespace
{
    struct Link
    {
        std::unique_ptr<StreamingSocket> sock;
        MemoryBlock pending;
        int port = 0;

        bool connect()
        {
            for (int p = evkai::kFirstPort; p <= evkai::kLastPort; ++p)
            {
                auto s = std::make_unique<StreamingSocket>();
                if (s->connect ("127.0.0.1", p, 400)) { sock = std::move (s); port = p; pending.reset(); return true; }
            }
            return false;
        }
        // one request line out, one reply line back; false when Evenkeel isn't there (or went away)
        bool ask (const String& line, String& reply)
        {
            for (int attempt = 0; attempt < 2; ++attempt)
            {
                if ((sock == nullptr || ! sock->isConnected()) && ! connect()) return false;
                const String out = line + "\n";
                if (sock->write (out.toRawUTF8(), (int) out.getNumBytesAsUTF8()) < 0) { sock.reset(); continue; }
                char buf[8192];
                const auto until = Time::getMillisecondCounter() + 330000;
                for (;;)
                {
                    const auto* data = static_cast<const char*> (pending.getData());
                    if (const auto* nl = static_cast<const char*> (std::memchr (data, '\n', pending.getSize())))
                    {
                        reply = String::fromUTF8 (data, (int) (nl - data));
                        pending.removeSection (0, (size_t) (nl - data) + 1);
                        return true;
                    }
                    if (Time::getMillisecondCounter() > until) { sock.reset(); return false; }
                    const int r = sock->waitUntilReady (true, 500);
                    if (r < 0) { sock.reset(); break; }
                    if (r == 0) continue;
                    const int n = sock->read (buf, (int) sizeof (buf), false);
                    if (n <= 0) { sock.reset(); break; }
                    pending.append (buf, (size_t) n);
                }
            }
            return false;
        }
    };

    var object() { return var (new DynamicObject()); }
    void send (const var& msg)
    {
        std::cout << JSON::toString (msg, true).toStdString() << "\n";
        std::cout.flush();
    }
    void respond (const var& id, const var& result)
    {
        auto m = object();
        m.getDynamicObject()->setProperty ("jsonrpc", "2.0");
        m.getDynamicObject()->setProperty ("id", id);
        m.getDynamicObject()->setProperty ("result", result);
        send (m);
    }
    void fail (const var& id, int code, const String& message)
    {
        auto m = object(), e = object();
        e.getDynamicObject()->setProperty ("code", code);
        e.getDynamicObject()->setProperty ("message", message);
        m.getDynamicObject()->setProperty ("jsonrpc", "2.0");
        m.getDynamicObject()->setProperty ("id", id);
        m.getDynamicObject()->setProperty ("error", e);
        send (m);
    }
    var textResult (const String& text, bool isError)
    {
        auto content = object();
        content.getDynamicObject()->setProperty ("type", "text");
        content.getDynamicObject()->setProperty ("text", text);
        auto r = object();
        r.getDynamicObject()->setProperty ("content", Array<var> { content });
        r.getDynamicObject()->setProperty ("isError", isError);
        return r;
    }
}

int main (int argc, char** argv)
{
    if (argc > 1 && String (argv[1]) == "--version") { std::cout << "evenkeel-mcp " << JucePlugin_VersionString << "\n"; return 0; }
    std::ios::sync_with_stdio (false);
    Link link;
    std::string raw;
    while (std::getline (std::cin, raw))
    {
        const String line = String::fromUTF8 (raw.c_str()).trim();
        if (line.isEmpty()) continue;
        const var msg = JSON::parse (line);
        if (! msg.isObject()) { fail (var(), -32700, "Parse error"); continue; }
        const String method = msg["method"].toString();
        const bool isRequest = msg.hasProperty ("id");
        const var id = msg["id"];
        if (! isRequest) continue;                                   // notifications (initialized, cancelled...): nothing to say
        if (method == "initialize")
        {
            auto r = object(), caps = object(), tools = object(), info = object();
            const var asked = msg["params"]["protocolVersion"];
            r.getDynamicObject()->setProperty ("protocolVersion", asked.isString() ? asked : var ("2025-06-18"));
            tools.getDynamicObject()->setProperty ("listChanged", false);
            caps.getDynamicObject()->setProperty ("tools", tools);
            r.getDynamicObject()->setProperty ("capabilities", caps);
            info.getDynamicObject()->setProperty ("name", "evenkeel");
            info.getDynamicObject()->setProperty ("title", "Evenkeel");
            info.getDynamicObject()->setProperty ("version", JucePlugin_VersionString);
            r.getDynamicObject()->setProperty ("serverInfo", info);
            r.getDynamicObject()->setProperty ("instructions", evkai::instructions());
            respond (id, r);
        }
        else if (method == "ping") respond (id, object());
        else if (method == "tools/list")
        {
            auto r = object();
            r.getDynamicObject()->setProperty ("tools", JSON::parse (evkai::toolsJson()));
            respond (id, r);
        }
        else if (method == "tools/call")
        {
            const String name = msg["params"]["name"].toString();
            auto req = object();
            req.getDynamicObject()->setProperty ("tool", name);
            req.getDynamicObject()->setProperty ("arguments", msg["params"]["arguments"].isObject() ? msg["params"]["arguments"] : object());
            String reply;
            if (! link.ask (JSON::toString (req, true), reply))
            {
                respond (id, textResult ("Evenkeel isn't answering on this computer. Open Evenkeel and switch on \"Allow AI assistants\" "
                                         "(the Display tab beside the keyboard), then try again.", true));
                continue;
            }
            const var r = JSON::parse (reply);
            respond (id, textResult (r["text"].toString(), ! (bool) r["ok"]));
        }
        else if (method == "resources/list") { auto r = object(); r.getDynamicObject()->setProperty ("resources", Array<var>()); respond (id, r); }
        else if (method == "prompts/list") { auto r = object(); r.getDynamicObject()->setProperty ("prompts", Array<var>()); respond (id, r); }
        else fail (id, -32601, "Method not found: " + method);
    }
    return 0;
}
