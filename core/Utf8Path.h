// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - file paths arrive as UTF-8 text. On a Mac or Linux that's what the system takes; Windows reads a plain
// string as its old code page, so a folder with an accent in its name (C:\Users\José) wouldn't open. These make the
// path from UTF-8 everywhere.
#pragma once
#include <filesystem>
#include <string>

namespace evk {
inline std::filesystem::path u8path(const std::string& s) { return std::filesystem::u8path(s); }
inline std::string u8str(const std::filesystem::path& p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); }
}
