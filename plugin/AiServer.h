// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the AI assistant's door: a small server on this computer only (127.0.0.1), on when "Allow AI assistants" is.
// The bridge an AI app starts (evenkeel-mcp, from the Claude extension) connects here and sends one request a line:
//   {"tool": "<name>", "arguments": {...}}   ->   {"ok": true|false, "text": "..."}
// Each request runs on the message thread (AiTools), as if done in the window; the server only carries the words.
#pragma once
#include <juce_events/juce_events.h>
#include <memory>
#include <mutex>
#include <vector>

class EvenkeelProcessor;
class AiTools;

class AiServer : private juce::Thread
{
public:
    explicit AiServer (EvenkeelProcessor& p);
    ~AiServer() override;
    // starts listening on the first free port from evkai::kFirstPort; false (and why) when none is free
    bool start (juce::String& why);
    void stop();
    int port() const { return listeningOn; }
    // one request, as the bridge sends it, answered as the bridge expects (message thread; the connections call it there)
    juce::String handle (const juce::String& line);

private:
    void run() override;
    EvenkeelProcessor& proc;
    std::unique_ptr<AiTools> tools;
    std::unique_ptr<juce::StreamingSocket> listener;
    int listeningOn = 0;
    struct Connection;
    std::mutex connLock;
    std::vector<std::unique_ptr<Connection>> connections;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
};
