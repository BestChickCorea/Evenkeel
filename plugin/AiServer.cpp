// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the AI assistant's door (see AiServer.h).
#include "AiServer.h"
#include "AiTools.h"
#include "AiToolDefs.h"

struct AiServer::Connection : juce::Thread
{
    Connection (AiServer& s, juce::StreamingSocket* sock) : juce::Thread ("Evenkeel AI connection"), server (s), socket (sock) {}
    ~Connection() override { signalThreadShouldExit(); socket->close(); stopThread (3000); }
    void run() override
    {
        juce::MemoryBlock pending;
        char buf[4096];
        while (! threadShouldExit() && socket->isConnected())
        {
            const int ready = socket->waitUntilReady (true, 200);
            if (ready < 0) break;
            if (ready == 0) continue;
            const int n = socket->read (buf, (int) sizeof (buf), false);
            if (n <= 0) break;
            pending.append (buf, (size_t) n);
            if (pending.getSize() > (8 << 20)) break;                     // (a line can't be this long: not the bridge)
            for (;;)
            {
                const auto* data = static_cast<const char*> (pending.getData());
                const auto* nl = static_cast<const char*> (std::memchr (data, '\n', pending.getSize()));
                if (nl == nullptr) break;
                const juce::String line = juce::String::fromUTF8 (data, (int) (nl - data));
                pending.removeSection (0, (size_t) (nl - data) + 1);
                if (line.trim().isEmpty()) continue;
                const juce::String reply = answer (line) + "\n";
                if (socket->write (reply.toRawUTF8(), (int) reply.getNumBytesAsUTF8()) < 0) return;
            }
        }
    }
    // runs the request on the message thread and waits for it (a long render can take a few seconds)
    juce::String answer (const juce::String& line)
    {
        struct Job { juce::WaitableEvent done; juce::String reply; };
        auto job = std::make_shared<Job>();
        std::weak_ptr<bool> alive = server.alive;
        AiServer* s = &server;
        juce::MessageManager::callAsync ([job, alive, s, line]
        {
            if (alive.lock() != nullptr) job->reply = s->handle (line);
            job->done.signal();
        });
        for (int waited = 0; ! job->done.wait (200); waited += 200)
            if (threadShouldExit() || waited > 300000)
                return R"({"ok":false,"text":"Evenkeel didn't answer in time (is a dialog open in its window?)."})";
        return job->reply;
    }
    AiServer& server;
    std::unique_ptr<juce::StreamingSocket> socket;
};

AiServer::AiServer (EvenkeelProcessor& p) : juce::Thread ("Evenkeel AI server"), proc (p), tools (std::make_unique<AiTools> (p)) {}

AiServer::~AiServer() { stop(); }

bool AiServer::start (juce::String& why)
{
    if (listener != nullptr) return true;
    for (int port = evkai::kFirstPort; port <= evkai::kLastPort; ++port)
    {
        auto l = std::make_unique<juce::StreamingSocket>();
        if (l->createListener (port, "127.0.0.1")) { listener = std::move (l); listeningOn = port; break; }
    }
    if (listener == nullptr)
    {
        why = "ports " + juce::String (evkai::kFirstPort) + "-" + juce::String (evkai::kLastPort) + " are all taken (too many Evenkeels open, or another program)";
        return false;
    }
    startThread();
    return true;
}

void AiServer::stop()
{
    *alive = false;
    alive = std::make_shared<bool> (true);
    signalThreadShouldExit();
    if (listener != nullptr) listener->close();
    stopThread (3000);
    listener.reset();
    listeningOn = 0;
    std::lock_guard<std::mutex> g (connLock);
    connections.clear();
}

void AiServer::run()
{
    while (! threadShouldExit() && listener != nullptr)
    {
        std::unique_ptr<juce::StreamingSocket> s (listener->waitForNextConnection());
        if (s == nullptr) { if (threadShouldExit()) break; juce::Thread::sleep (50); continue; }
        if (s->getHostName() != "127.0.0.1" && s->getHostName() != "localhost") continue;   // (only this computer)
        std::lock_guard<std::mutex> g (connLock);
        connections.erase (std::remove_if (connections.begin(), connections.end(), [] (auto& c) { return ! c->isThreadRunning(); }), connections.end());
        connections.push_back (std::make_unique<Connection> (*this, s.release()));
        connections.back()->startThread();
    }
}

juce::String AiServer::handle (const juce::String& line)
{
    auto* reply = new juce::DynamicObject();
    const juce::var r (reply);
    const juce::var req = juce::JSON::parse (line);
    if (! req.isObject() || ! req.hasProperty ("tool"))
    {
        reply->setProperty ("ok", false);
        reply->setProperty ("text", "Not a request Evenkeel understands (expected {\"tool\": ..., \"arguments\": {...}}).");
    }
    else
    {
        bool err = false;
        juce::String text;
        try { text = tools->call (req["tool"].toString(), req["arguments"], err); }
        catch (const std::exception& e) { err = true; text = juce::String ("Evenkeel hit a problem: ") + e.what(); }
        reply->setProperty ("ok", ! err);
        reply->setProperty ("text", text);
    }
    return juce::JSON::toString (r, true);
}
