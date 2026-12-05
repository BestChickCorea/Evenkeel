// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the synth's own preset pan memories and micro tunings, read from the owner's bulk dumps.
// Nothing here ships any of the synth's data: it only recognises what a dump holds (by name) and keeps it while
// Evenkeel runs. collect2.sh gets the dumps by copying presets into internal memory (pans, micro tunings) first.
#include "VoiceFileDisk.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <mutex>
#include <optional>

namespace evk {

PanMemory decodePanRecord(const uint8_t* b);   // VoiceFileDisk.cpp
const PanMemory& builtInPresetPan(int index);   // Pan.cpp
const PanMemory* realPresetPan(int index);
bool realPresetTuning(int preset, float pitch[128]);

namespace {
std::array<std::optional<PanMemory>, 64> gPans;
std::array<std::optional<std::array<float, 128>>, 65> gTunings;   // 1-64

std::string norm(const std::string& s) {
    std::string o;
    for (char c : s) if (c != ' ' && c != 0) o += char(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

int panByName(const std::string& name) {
    const std::string n = norm(name);
    if (n.empty()) return -1;
    for (int k = 0; k < 64; ++k) if (norm(builtInPresetPan(k).name) == n) return k;
    return -1;
}

const char* kKeyNames[12] = {"c", "c#", "d", "d#", "e", "f", "f#", "g", "g#", "a", "a#", "b"};
int keyIndex(const std::string& k) {
    for (int i = 0; i < 12; ++i) if (k == kKeyNames[i]) return i;
    static const char* flats[12] = {"", "db", "", "eb", "", "", "gb", "", "ab", "", "bb", ""};
    for (int i = 0; i < 12; ++i) if (flats[i][0] && k == flats[i]) return i;
    return -1;
}

// the preset number (1-64) a tuning's name stands for, or 0
int tuningByName(const std::string& name) {
    const std::string n = norm(name);
    if (n.rfind("equal", 0) == 0) return 1;
    struct Family { const char* prefix; int first; int firstKey; };   // presets first..first+11, first one in firstKey
    static const Family fam[] = {{"pmajor", 2, 0}, {"puremajor", 2, 0}, {"pminor", 14, 9}, {"pureminor", 14, 9},
                                 {"meantone", 26, 0}, {"meant", 26, 0}, {"pythagorean", 38, 0}, {"pythag", 38, 0}, {"pyth", 38, 0}};
    for (const auto& f : fam)
        if (n.rfind(f.prefix, 0) == 0) {
            const int k = keyIndex(n.substr(std::string(f.prefix).size()));
            if (k >= 0) return f.first + (k - f.firstKey + 12) % 12;
        }
    static const char* rest[15] = {"werckmeist", "kirnberger", "vallotti&y", "1/4shift", "1/4tone", "1/8tone", "justadjust",
                                   "bigchord", "logequal", "1/4tonelo", "harmonica", "reverse", "fareast", "blue", "question-1"};
    for (int i = 0; i < 15; ++i) if (n == rest[i]) return 50 + i;
    if (n == "question-i") return 64;
    return 0;
}

std::mutex gLock;
} // namespace

const PanMemory* realPresetPan(int index) {
    if (index < 0 || index > 63 || !gPans[size_t(index)]) return nullptr;
    return &*gPans[size_t(index)];
}

bool presetPanReal(int index) { return realPresetPan(index) != nullptr; }
bool presetTuningReal(int p) { return p >= 1 && p <= 64 && gTunings[size_t(p)].has_value(); }
int presetPanCount() { int n = 0; for (auto& p : gPans) n += p.has_value(); return n; }
int presetTuningCount() { int n = 0; for (auto& t : gTunings) n += t.has_value(); return n; }

// a dumped tuning, or a key of pure major / pure minor / mean tone moved from a dumped key of the same family
bool realPresetTuning(int p, float pitch[128]) {
    if (p < 1 || p > 64) return false;
    if (gTunings[size_t(p)]) { std::copy(gTunings[size_t(p)]->begin(), gTunings[size_t(p)]->end(), pitch); return true; }
    int first = 0, rootOfFirst = 0;
    if (p >= 2 && p <= 13) first = 2;
    else if (p >= 14 && p <= 25) { first = 14; rootOfFirst = 9; }
    else if (p >= 26 && p <= 37) first = 26;
    else if (p >= 38 && p <= 49) first = 38;
    if (first == 0) return false;
    int src = 0;
    for (int q = first; q < first + 12 && !src; ++q) if (gTunings[size_t(q)]) src = q;
    if (!src) return false;
    const auto& t = *gTunings[size_t(src)];
    double dev[12];                                    // semitones away from equal, per pitch class (around C3)
    for (int pc = 0; pc < 12; ++pc) dev[pc] = t[size_t(60 + pc)] - (60 + pc);
    const int shift = ((p - first) - (src - first) + 12) % 12;   // keys to move up (each family runs up by semitones)
    (void) rootOfFirst;                                          // (pure minor starts on A; moving works the same)
    double moved[12];
    for (int pc = 0; pc < 12; ++pc) moved[pc] = dev[(pc - shift + 12) % 12];
    const double a = moved[9] - dev[9];                // keep A where the dumped key has it
    for (int n = 0; n < 128; ++n) pitch[n] = float(n + moved[n % 12] - a);
    return true;
}

PresetDataCount loadPresetData(const std::vector<uint8_t>& data) {
    PresetDataCount c;
    std::lock_guard<std::mutex> g(gLock);
    size_t i = 0;
    while (i < data.size()) {
        if (data[i] != 0xF0) { ++i; continue; }
        size_t j = i + 1;
        while (j < data.size() && data[j] != 0xF7) ++j;
        if (j >= data.size()) break;
        const uint8_t* m = data.data() + i;
        const size_t len = j - i + 1;
        if (len > 34 && m[1] == 0x43 && m[3] == 0x7A) {
            const std::string sig(reinterpret_cast<const char*>(m) + 6, 10);
            const uint8_t* d = m + 32;
            if (sig == "LM  8101PN" && len >= 32 + 27 + 2) {
                PanMemory p = decodePanRecord(d);
                const int k = panByName(p.name);
                if (k >= 0) { p.name = builtInPresetPan(k).name; gPans[size_t(k)] = p; ++c.pans; }
            } else if (sig == "LM  8101MT" && len >= 32 + 266 + 2) {
                const int p = tuningByName(std::string(reinterpret_cast<const char*>(d) + 256, 10));
                if (p >= 1) {
                    int raw[128];
                    for (int n = 0; n < 128; ++n) raw[n] = d[2 * n] * 128 + d[2 * n + 1];
                    std::array<float, 128> t{};
                    decodeMicroTable(raw, t.data());
                    gTunings[size_t(p)] = t;
                    ++c.tunings;
                }
            }
        }
        i = j + 1;
    }
    return c;
}

void clearPresetData() {
    std::lock_guard<std::mutex> g(gLock);
    for (auto& p : gPans) p.reset();
    for (auto& t : gTunings) t.reset();
}

} // namespace evk
