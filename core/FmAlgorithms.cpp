// SPDX-License-Identifier: AGPL-3.0-or-later
#include "FmAlgorithms.h"
#include "FmEngine.h"
#include "VoiceFileDisk.h"
#include <algorithm>
#include <cstring>

namespace evk {
namespace {
// Per operator OP6..OP1: input 1 source, input 2 source, register it stores to, accumulator flags (start/add, keep).
// Sources: 0 off, 1 the operator before, 2 the sample element, 3-5 register 1-3, 6-8 feedback from register 1-3,
// 9 the accumulator, 10 noise. 25 algorithms: the most common wiring of each on 25 real SY77 disk files (1,800 voices).
// The other 20 (marked) are wired here from Yamaha's "FM Element Edit Reference" chart, in the same style: the chart
// gives which operator modulates which and which are carriers; the register and accumulator bytes follow the patterns
// the SY77 writes for the 25 seen on disk, and each gets a feedback input on operator 6 (level 0) as most of those do.
// Every one of the 45 is checked against the chart's connections (tools/alg_test).
struct Alg { int number; int w[6][5]; };
const Alg kAlgs[] = {
    { 1, {{0, 8, 0, 1, 0}, {1, 7, 0, 0, 1}, {1, 6, 1, 0, 1}, {1, 0, 2, 0, 1}, {1, 0, 3, 0, 1}, {1, 0, 0, 1, 0}}},
    { 2, {{0, 0, 1, 1, 0}, {0, 0, 2, 0, 1}, {1, 9, 3, 1, 0}, {1, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 2, 0, 1, 0}}},
    { 3, {{0, 6, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 3, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 1, 0}}},   // wired here from Yamaha's chart
    { 4, {{6, 7, 1, 1, 0}, {7, 0, 2, 0, 1}, {1, 7, 3, 0, 1}, {1, 8, 0, 0, 1}, {1, 9, 0, 0, 1}, {1, 0, 0, 1, 0}}},
    { 5, {{0, 6, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 3, 0, 1, 0}}},   // wired here from Yamaha's chart
    { 6, {{0, 8, 3, 1, 0}, {0, 0, 0, 1, 1}, {0, 0, 0, 1, 1}, {9, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 1, 0}}},   // wired here from Yamaha's chart
    { 7, {{0, 8, 3, 0, 1}, {1, 0, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 3, 0, 0, 1}, {1, 0, 0, 1, 0}}},   // wired here from Yamaha's chart
    { 8, {{0, 8, 3, 1, 0}, {0, 0, 0, 1, 1}, {0, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 9, 0, 0, 1}, {1, 0, 0, 1, 0}}},   // wired here from Yamaha's chart
    { 9, {{0, 8, 3, 1, 0}, {0, 0, 0, 1, 1}, {9, 0, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 3, 0, 0, 1}, {1, 0, 0, 1, 0}}},   // wired here from Yamaha's chart
    {10, {{6, 7, 1, 0, 1}, {1, 6, 0, 1, 0}, {8, 6, 3, 0, 1}, {1, 6, 0, 0, 1}, {1, 7, 2, 0, 1}, {1, 9, 0, 1, 0}}},
    {11, {{6, 0, 1, 1, 0}, {0, 0, 2, 1, 1}, {0, 0, 3, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 9, 0, 1, 0}}},
    {12, {{0, 6, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 3, 0, 0, 1}, {1, 0, 2, 0, 1}, {0, 0, 0, 0, 1}, {1, 4, 0, 1, 0}}},   // wired here from Yamaha's chart
    {13, {{0, 6, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 3, 2, 0, 1}, {0, 0, 0, 0, 1}, {1, 4, 0, 1, 0}}},   // wired here from Yamaha's chart
    {14, {{0, 8, 3, 1, 0}, {0, 0, 0, 1, 1}, {0, 0, 0, 1, 1}, {0, 0, 0, 1, 1}, {9, 0, 0, 0, 1}, {1, 0, 0, 1, 0}}},   // wired here from Yamaha's chart
    {15, {{0, 8, 3, 1, 0}, {0, 0, 0, 1, 1}, {0, 0, 0, 1, 1}, {9, 0, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 3, 0, 1, 0}}},   // wired here from Yamaha's chart
    {16, {{6, 10, 1, 1, 0}, {0, 0, 2, 0, 1}, {1, 0, 0, 1, 1}, {0, 0, 3, 0, 1}, {1, 0, 0, 0, 1}, {1, 9, 0, 1, 0}}},
    {17, {{0, 6, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 3, 2, 0, 1}, {0, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 4, 0, 1, 0}}},   // wired here from Yamaha's chart
    {18, {{0, 8, 3, 1, 0}, {0, 0, 0, 1, 1}, {0, 0, 0, 1, 1}, {0, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 9, 0, 1, 0}}},   // wired here from Yamaha's chart
    {19, {{0, 6, 1, 0, 1}, {7, 0, 2, 1, 0}, {6, 8, 0, 1, 1}, {8, 0, 3, 0, 1}, {1, 3, 0, 0, 1}, {1, 9, 0, 1, 0}}},
    {20, {{6, 7, 1, 1, 0}, {6, 7, 2, 1, 1}, {7, 6, 0, 1, 1}, {7, 6, 0, 1, 1}, {8, 7, 3, 0, 1}, {1, 9, 0, 1, 0}}},
    {21, {{6, 10, 1, 1, 0}, {1, 0, 2, 0, 1}, {1, 8, 0, 0, 1}, {1, 6, 3, 0, 1}, {1, 0, 0, 1, 0}, {10, 6, 0, 1, 1}}},
    {22, {{0, 6, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 3, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 1, 0}, {0, 0, 0, 1, 1}}},   // wired here from Yamaha's chart
    {23, {{0, 6, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 3, 0, 0, 1}, {1, 0, 0, 1, 0}, {0, 0, 0, 1, 1}}},   // wired here from Yamaha's chart
    {24, {{0, 6, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 3, 0, 1, 0}, {0, 0, 0, 1, 1}}},   // wired here from Yamaha's chart
    {25, {{0, 8, 3, 1, 0}, {0, 0, 0, 1, 1}, {0, 0, 0, 1, 1}, {9, 0, 0, 0, 1}, {1, 0, 0, 1, 0}, {0, 0, 0, 1, 1}}},   // wired here from Yamaha's chart
    {26, {{0, 8, 3, 0, 1}, {1, 0, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 3, 0, 1, 0}, {0, 0, 0, 1, 1}}},   // wired here from Yamaha's chart
    {27, {{6, 0, 1, 1, 0}, {0, 0, 0, 1, 1}, {8, 0, 3, 0, 1}, {1, 7, 2, 0, 1}, {1, 9, 0, 1, 0}, {2, 6, 0, 1, 1}}},
    {28, {{0, 8, 3, 1, 0}, {0, 0, 0, 1, 1}, {9, 0, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 3, 0, 1, 0}, {0, 0, 0, 1, 1}}},   // wired here from Yamaha's chart
    {29, {{0, 8, 3, 1, 0}, {0, 0, 0, 1, 1}, {0, 0, 0, 1, 1}, {0, 0, 0, 1, 1}, {9, 0, 0, 1, 0}, {0, 0, 0, 1, 1}}},   // wired here from Yamaha's chart
    {30, {{0, 0, 1, 1, 0}, {1, 0, 2, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 1, 0}, {0, 8, 3, 0, 1}, {1, 0, 0, 1, 1}}},
    {31, {{0, 0, 1, 1, 0}, {0, 0, 2, 0, 1}, {1, 9, 0, 0, 1}, {1, 0, 0, 1, 0}, {8, 0, 3, 0, 1}, {1, 0, 0, 1, 1}}},
    {32, {{0, 0, 1, 1, 0}, {0, 0, 2, 0, 1}, {1, 0, 0, 0, 1}, {1, 9, 0, 1, 0}, {8, 0, 3, 0, 1}, {1, 0, 0, 1, 1}}},
    {33, {{0, 0, 1, 1, 0}, {2, 0, 0, 1, 1}, {2, 7, 2, 0, 1}, {1, 9, 0, 1, 0}, {8, 2, 3, 0, 1}, {1, 2, 0, 1, 1}}},
    {34, {{0, 0, 1, 1, 0}, {1, 0, 2, 0, 1}, {1, 0, 0, 1, 0}, {0, 0, 3, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 1, 1}}},
    {35, {{0, 0, 0, 1, 0}, {7, 0, 3, 0, 1}, {1, 9, 0, 1, 0}, {10, 0, 2, 0, 1}, {1, 6, 0, 0, 1}, {1, 2, 1, 1, 1}}},
    {36, {{0, 0, 2, 1, 0}, {0, 0, 3, 0, 1}, {1, 9, 0, 1, 0}, {6, 0, 1, 0, 1}, {0, 0, 0, 0, 1}, {1, 3, 0, 1, 1}}},
    {37, {{0, 8, 3, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 1, 0}, {0, 0, 0, 1, 1}, {0, 0, 0, 1, 1}}},   // wired here from Yamaha's chart
    {38, {{10, 0, 1, 1, 0}, {0, 0, 2, 0, 1}, {1, 9, 3, 0, 1}, {1, 0, 0, 1, 0}, {0, 0, 0, 1, 1}, {6, 0, 0, 1, 1}}},
    {39, {{0, 0, 1, 1, 0}, {0, 0, 2, 0, 1}, {1, 0, 3, 0, 1}, {1, 9, 0, 1, 0}, {0, 0, 0, 1, 1}, {0, 0, 0, 1, 1}}},
    {40, {{0, 0, 2, 1, 0}, {1, 0, 3, 0, 1}, {1, 0, 0, 1, 0}, {0, 6, 1, 0, 1}, {1, 0, 0, 1, 1}, {3, 10, 0, 1, 1}}},
    {41, {{0, 0, 2, 1, 0}, {8, 0, 3, 0, 1}, {1, 9, 0, 1, 0}, {0, 6, 1, 0, 1}, {1, 0, 0, 1, 1}, {3, 0, 0, 1, 1}}},
    {42, {{6, 0, 1, 0, 1}, {1, 0, 0, 1, 0}, {7, 0, 2, 0, 1}, {1, 0, 0, 1, 1}, {8, 0, 3, 0, 1}, {1, 0, 0, 1, 1}}},
    {43, {{6, 7, 1, 1, 0}, {1, 7, 2, 0, 1}, {1, 3, 0, 1, 0}, {4, 3, 0, 1, 1}, {4, 3, 0, 1, 1}, {4, 3, 0, 1, 1}}},
    {44, {{0, 6, 1, 0, 1}, {1, 7, 0, 1, 0}, {3, 8, 2, 1, 1}, {3, 7, 3, 1, 1}, {3, 8, 0, 1, 1}, {3, 7, 0, 1, 1}}},
    {45, {{0, 0, 1, 1, 0}, {0, 0, 2, 1, 1}, {2, 0, 3, 1, 1}, {2, 0, 0, 1, 1}, {2, 0, 0, 1, 1}, {2, 0, 0, 1, 1}}},
};
const Alg* find(int n) { for (auto& a : kAlgs) if (a.number == n) return &a; return nullptr; }
bool isFeedbackLike(int code) { return (code >= 6 && code <= 8) || code == 2 || code == 10; }

// the routing an algorithm makes, through the same analysis the engine and the diagram use
Routing routingOf(const Alg& a) {
    FmElement e;
    for (int i = 0; i < 6; ++i) {
        Operator& o = e.ops[i];
        o.op = 6 - i; o.src0 = a.w[i][0]; o.src1 = a.w[i][1]; o.dst = a.w[i][2]; o.oac0 = a.w[i][3]; o.oac1 = a.w[i][4];
        o.shift0 = o.src0 && !isFeedbackLike(o.src0) ? 7 : 0; o.shift1 = o.src1 && !isFeedbackLike(o.src1) ? 7 : 0;
    }
    return analyseRouting(e);
}
} // namespace

bool algorithmKnown(int n) { return find(n) != nullptr; }
int algorithmsKnown() { return int(sizeof kAlgs / sizeof kAlgs[0]); }

std::string algorithmSummary(int n) {
    const Alg* a = find(n);
    if (!a) return {};
    const Routing r = routingOf(*a);
    std::string s;
    for (auto& e : r.edges) {
        if (e.kind != Edge::Thru && e.kind != Edge::Register && e.kind != Edge::Accumulator) continue;
        if (!s.empty()) s += ", ";
        s += std::to_string(e.from) + ">" + std::to_string(e.to);
    }
    s += s.empty() ? "out" : "; out";
    for (int c : r.carriers) s += " " + std::to_string(c);
    return s;
}

std::vector<int> algorithmCarriers(int n) {
    const Alg* a = find(n);
    return a ? routingOf(*a).carriers : std::vector<int>{};
}

bool applyAlgorithm(uint8_t* el, int n) {
    const Alg* a = find(n);
    if (!a) return false;
    const Routing r = routingOf(*a);
    const int nCar = int(r.carriers.size());
    for (int i = 0; i < 6; ++i) {
        uint8_t* b = el + 39 * i;
        const int old0 = b[19] & 15, old1 = b[19] >> 4, lv0 = b[21] & 7, lv1 = (b[21] >> 3) & 7;
        const int s0 = a->w[i][0], s1 = a->w[i][1];
        auto level = [](int oldCode, int oldLevel, int code) {
            if (code == 0) return 0;
            if (oldCode != 0 && isFeedbackLike(oldCode) == isFeedbackLike(code)) return oldLevel;   // an input that stays keeps its level
            return isFeedbackLike(code) ? 0 : 7;
        };
        const int n0 = level(old0, lv0, s0), n1 = level(old1, lv1, s1);
        b[19] = uint8_t(s0 | (s1 << 4));
        b[20] = uint8_t((b[20] & ~0x1F) | a->w[i][2] | (a->w[i][3] << 2) | (a->w[i][4] << 4));
        b[21] = uint8_t((b[21] & 0xC0) | n0 | (n1 << 3));
        const int k = 6 - i;
        const bool carrier = std::find(r.carriers.begin(), r.carriers.end(), k) != r.carriers.end();
        b[22] = carrier ? uint8_t(nCar <= 1 ? 0 : nCar == 2 ? 1 : nCar) : 0;   // output level correction for the carrier count
    }
    el[234] = uint8_t(n - 1);
    return true;
}

} // namespace evk
