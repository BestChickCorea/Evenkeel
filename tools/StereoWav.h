// SPDX-License-Identifier: AGPL-3.0-or-later
// Shared by the command-line tools: write a normalised 16-bit stereo WAV.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <vector>

inline void writeStereoWav(const char* path, const std::vector<float>& L, const std::vector<float>& R, int sr, bool soft = false) {
    float peak = 1e-9f;
    for (size_t i = 0; i < L.size(); ++i) peak = std::max({peak, std::fabs(L[i]), std::fabs(R[i])});
    std::ofstream f(path, std::ios::binary);
    auto w32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto w16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t bytes = uint32_t(L.size() * 4);
    f.write("RIFF", 4); w32(36 + bytes); f.write("WAVEfmt ", 8);
    w32(16); w16(1); w16(2); w32(uint32_t(sr)); w32(uint32_t(sr * 4)); w16(4); w16(16);
    f.write("data", 4); w32(bytes);
    auto s = [&](float v) { const float x = soft ? std::tanh(v / peak * 1.2f) * 0.85f : v / peak * 0.8f; return uint16_t(int16_t(std::lround(x * 32767.f))); };
    for (size_t i = 0; i < L.size(); ++i) { w16(s(L[i])); w16(s(R[i])); }
}
