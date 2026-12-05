// SPDX-License-Identifier: AGPL-3.0-or-later
// Writes Evenkeel's wave ROM (112 waves following the SY77's preset wave list) as WAV files into a folder.
// usage: evk_makerom FOLDER          (the app does the same thing from File > Wave sounds)
#include "../core/WaveRom.h"
#include <chrono>
#include <cstdio>

int main(int argc, char** argv) {
    if (argc < 2) { std::puts("usage: evk_makerom FOLDER"); return 2; }
    const auto t0 = std::chrono::steady_clock::now();
    std::string report;
    const int files = evk::rom::writeRom(argv[1], report, [](int n) { std::printf("\r%3d / 112", n); std::fflush(stdout); return true; });
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("\n%d files written in %.1f s%s%s\n", files, s, report.empty() ? "" : "\n", report.c_str());
    return report.empty() ? 0 : 1;
}
