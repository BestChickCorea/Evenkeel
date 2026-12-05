// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks all 45 FM algorithms against Yamaha's algorithm chart (SY77 "FM Element Edit Reference"): which operator
// modulates which, and which operators are carriers. Also checks that choosing each algorithm on a real voice wires it
// that way and sets the output level correction for its carrier count.
// usage: alg_test
#include "../core/FmAlgorithms.h"
#include "../core/FmEngine.h"
#include "../core/VoiceFileDisk.h"
#include <algorithm>
#include <cstdio>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace evk;

// The chart, read off Yamaha's sheet: modulator>modulated pairs; carriers.
struct Chart { int n; const char* edges; const char* carriers; };
const Chart kChart[] = {
    {1, "65 54 43 32 21", "1"}, {2, "54 64 43 32 21", "1"}, {3, "54 43 63 32 21", "1"}, {4, "54 43 32 62 21", "1"},
    {5, "54 43 32 21 61", "1"}, {6, "43 53 63 32 21", "1"}, {7, "43 32 65 52 21", "1"}, {8, "43 32 52 62 21", "1"},
    {9, "64 54 42 32 21", "1"}, {10, "43 32 21 65 51", "1"}, {11, "43 32 21 51 61", "1"}, {12, "54 64 43 31 21", "1"},
    {13, "54 43 63 31 21", "1"}, {14, "32 42 52 62 21", "1"}, {15, "43 53 63 31 21", "1"}, {16, "32 21 54 41 61", "1"},
    {17, "32 21 54 64 41", "1"}, {18, "32 21 41 51 61", "1"}, {19, "32 62 21 41 51", "1"}, {20, "21 31 41 51 61", "1"},
    {21, "65 54 43 32", "2 1"}, {22, "54 64 43 32", "2 1"}, {23, "54 43 63 32", "2 1"}, {24, "54 43 32 62", "2 1"},
    {25, "43 53 63 32", "2 1"}, {26, "43 32 65 52", "2 1"}, {27, "43 32 52 62", "2 1"}, {28, "64 54 42 32", "2 1"},
    {29, "32 42 52 62", "2 1"}, {30, "65 54 43 21", "3 1"}, {31, "54 64 43 21", "3 1"}, {32, "54 43 63 21", "3 1"},
    {33, "43 53 63 21", "3 1"}, {34, "65 54 32 21", "4 1"}, {35, "54 64 32 21", "4 1"}, {36, "54 64 21 31", "4 1"},
    {37, "65 54 43", "3 2 1"}, {38, "54 64 43", "3 2 1"}, {39, "54 43 63", "3 2 1"}, {40, "65 54 32 31", "4 2 1"},
    {41, "54 64 32 31", "4 2 1"}, {42, "65 43 21", "5 3 1"}, {43, "65 54 64 53 63 52 62 51 61", "4 3 2 1"},
    {44, "65 64 63 62 61", "5 4 3 2 1"}, {45, "", "6 5 4 3 2 1"},
};

static int fails = 0;

int main() {
    std::printf("%d of 45 algorithms known\n", algorithmsKnown());
    if (algorithmsKnown() != 45) { std::printf("FAIL not all 45 algorithms are known\n"); ++fails; }
    for (const auto& c : kChart) {
        std::set<std::pair<int, int>> want; std::istringstream es(c.edges); std::string t;
        while (es >> t) want.insert({t[0] - '0', t[1] - '0'});
        std::vector<int> wantCar; std::istringstream cs(c.carriers); int k;
        while (cs >> k) wantCar.push_back(k);
        std::sort(wantCar.begin(), wantCar.end());
        if (!algorithmKnown(c.n)) { std::printf("FAIL algorithm %d unknown\n", c.n); ++fails; continue; }
        // wire a blank FM element with it, then read it back the way the engine and the diagram do
        std::vector<uint8_t> el(313, 0);
        for (int i = 0; i < 6; ++i) el[(size_t) (39 * i + 21)] = 0;   // all input levels start at 0; applyAlgorithm sets them
        if (!applyAlgorithm(el.data(), c.n)) { std::printf("FAIL algorithm %d didn't apply\n", c.n); ++fails; continue; }
        FmElement e;
        for (int i = 0; i < 6; ++i) {
            const uint8_t* b = el.data() + 39 * i;
            Operator& o = e.ops[i];
            o.op = 6 - i; o.src0 = b[19] & 15; o.src1 = b[19] >> 4; o.shift0 = b[21] & 7; o.shift1 = (b[21] >> 3) & 7;
            o.dst = b[20] & 3; o.oac0 = (b[20] >> 2) & 3; o.oac1 = (b[20] >> 4) & 1; o.cor = b[22];
        }
        const Routing r = analyseRouting(e);
        std::set<std::pair<int, int>> got;
        for (auto& ed : r.edges)
            if (ed.kind == Edge::Thru || ed.kind == Edge::Register || ed.kind == Edge::Accumulator) got.insert({ed.from, ed.to});
        std::vector<int> car = r.carriers; std::sort(car.begin(), car.end());
        const bool ok = got == want && car == wantCar && el[234] == c.n - 1;
        // output level correction: on the carriers, by how many there are
        const int nc = int(wantCar.size()), corWant = nc <= 1 ? 0 : nc == 2 ? 1 : nc;
        bool corOk = true;
        for (int i = 0; i < 6; ++i) {
            const bool isCar = std::find(wantCar.begin(), wantCar.end(), 6 - i) != wantCar.end();
            if (el[(size_t) (39 * i + 22)] != (isCar ? corWant : 0)) corOk = false;
        }
        if (!ok || !corOk) {
            ++fails;
            std::printf("FAIL algorithm %d: got \"%s\"%s\n", c.n, algorithmSummary(c.n).c_str(), corOk ? "" : " (output level correction wrong)");
        }
    }
    std::printf("%s\n", fails ? "FAILURES" : "all 45 algorithms match Yamaha's chart");
    return fails ? 1 : 0;
}
