// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the AI assistant's actions as an AI app sees them (MCP tools): their names, what each does and what it
// takes. Shared by Evenkeel (AiTools, which carries them out) and the bridge an AI app starts (tools/evenkeel_mcp.cpp,
// which lists them even when Evenkeel isn't open yet). Plain text, no JUCE: one place to change a tool's description.
#pragma once

namespace evkai {

constexpr int kFirstPort = 47277;      // Evenkeel listens on 127.0.0.1, this port or the next free one up to kLastPort
constexpr int kLastPort = 47284;       // (one per Evenkeel open at once: a DAW with several instances)

const char* toolsJson();               // a JSON array of { name, title, description, inputSchema, annotations }
const char* instructions();            // what the AI app is told about Evenkeel when it connects (MCP "instructions")

} // namespace evkai
