// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks Evenkeel's wave ROM: writes it to a folder, then: every one of the 112 waves is there and loads through the
// ordinary WAV loader with the right root notes and loops; no silence, clipping or bad numbers; loops join without a
// click; pitched waves are in tune (autocorrelation on the loop or the start); shaped towards the original's measured
// character (brightness and level over time). Prints size and time.
// usage: rom_test [FOLDER]   (default: a temporary folder, removed afterwards)
#include "../core/WmWaves.h"
#include "../core/WaveRom.h"
#include "../core/WaveShape.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <set>

using namespace evk;
static int fails = 0;
static void check(bool ok, const std::string& what) { if (!ok) { ++fails; std::printf("FAIL %s\n", what.c_str()); } }

// fundamental near `expect` Hz, by normalised difference over lags within +-8 %
static double pitchOf(const std::vector<float>& d, size_t from, size_t len, double expect) {
    const double sr = rom::kRate;
    const int lo = int(sr / (expect * 1.08)), hi = int(sr / (expect * 0.92)) + 1;
    if (from + len + size_t(hi) + 2 > d.size()) len = d.size() > from + size_t(hi) + 2 ? d.size() - from - size_t(hi) - 2 : 0;
    if (len < 64) return 0;
    double best = 1e30; int bestLag = 0; std::vector<double> diff(size_t(hi) + 2, 0.0);
    for (int lag = lo - 1; lag <= hi + 1; ++lag) {
        double s = 0, e = 0;
        for (size_t i = from; i < from + len; ++i) { const double x = d[i] - d[i + size_t(lag)]; s += x * x; e += d[i] * d[i]; }
        diff[size_t(lag)] = s / (e + 1e-12);
        if (lag >= lo && lag <= hi && diff[size_t(lag)] < best) { best = diff[size_t(lag)]; bestLag = lag; }
    }
    // parabolic refinement
    const double a = diff[size_t(bestLag) - 1], b = diff[size_t(bestLag)], c = diff[size_t(bestLag) + 1];
    const double off = (a - 2 * b + c) != 0 ? 0.5 * (a - c) / (a - 2 * b + c) : 0;
    return sr / (bestLag + off);
}

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    const bool temp = argc < 2;
    const std::string folder = temp ? (fs::temp_directory_path() / "evk_rom_test").string() : argv[1];
    if (temp) fs::remove_all(folder);
    const auto t0 = std::chrono::steady_clock::now();
    std::string report;
    const int files = rom::writeRom(folder, report);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    check(report.empty(), "writing: " + report);
    check(rom::isInstalled(folder), "version stamp");
    uintmax_t bytes = 0;
    std::set<int> numbers, cardNumbers;
    for (auto& e : fs::directory_iterator(folder)) if (e.path().extension() == ".wav") {
        bytes += e.file_size();
        const auto fn = e.path().filename().string();
        if (fn[0] == 'c') cardNumbers.insert(std::stoi(fn.substr(1, 3))); else numbers.insert(std::stoi(fn.substr(0, 3)));
    }
    std::printf("%d files, %.1f MB, %.1f s to build\n", files, bytes / 1048576.0, secs);
    check(numbers.size() == 112, "all 112 waves have files (" + std::to_string(numbers.size()) + ")");
    check(cardNumbers.size() == 12, "the Drums 1 card's 12 waves have files (" + std::to_string(cardNumbers.size()) + ")");

    // through the normal loader
    WaveBank bank(*WaveBank::standard());
    std::string lr;
    const int loaded = bank.loadFolder(folder, lr);
    check(loaded == 124 && bank.userWaveCount() == 124, "the WAV loader takes all 112 + 12 (" + std::to_string(loaded) + ") " + lr);
    for (int c = 0; c < 12; ++c) check(bank.hasCard(c), "card wave " + std::to_string(c + 1) + " loaded");

    // every wave, every zone
    const std::set<int> sustainedPitched = {2, 3, 4, 5, 6, 8, 9, 10, 11, 24, 27, 37, 38, 39, 40, 41, 42, 43, 44, 48, 49, 55, 57, 59, 60, 61, 62, 63, 64, 65};
    const std::set<int> pluckedPitched = {1, 12, 13, 14, 17, 21, 23, 25, 32, 35, 45, 47, 52};   // (not the glockenspiel or xylophone: their overtones aren't harmonic)
    double worstCents = 0; std::string worstWhere;
    int loops = 0, zones = 0;
    for (int n = 1; n <= rom::kWaves; ++n) {
        const auto w = rom::make(n);
        const WaveSet* ws = w.card() ? bank.card(n - 113) : bank.preset(n - 1);
        check(ws != nullptr && !ws->standIn && ws->zones.size() == w.zones.size(), "wave " + std::to_string(n) + " loaded with all its zones");
        for (size_t zi = 0; zi < w.zones.size(); ++zi) {
            const auto& z = w.zones[zi];
            ++zones;
            const std::string where = rom::fileName(w, z);
            if (ws != nullptr && zi < ws->zones.size()) {
                check(int(ws->zones[zi].rootNote) == z.root, where + ": root note reads back");
                check(ws->zones[zi].loopStart == z.loopStart && ws->zones[zi].loopEnd == z.loopEnd, where + ": loop reads back");
            }
            double peak = 0, sum = 0; bool finite = true;
            for (float x : z.data) { finite &= std::isfinite(x); peak = std::max(peak, double(std::abs(x))); sum += double(x) * x; }
            const double rms = std::sqrt(sum / std::max<size_t>(1, z.data.size()));
            check(finite && peak <= 0.975 && peak > 0.005 && rms > 0.0002, where + ": level (peak " + std::to_string(peak) + ", rms " + std::to_string(rms) + ")");
            if (z.loopStart >= 0) {
                ++loops;
                check(z.loopEnd == int(z.data.size()) && z.loopEnd - z.loopStart >= 200, where + ": loop at the end, long enough");
                // the jump from the loop end back to its start is no bigger than the steps around it
                const auto& d = z.data;
                double local = 1e-6;
                for (int i = z.loopEnd - 40; i < z.loopEnd - 1; ++i) local = std::max(local, double(std::abs(d[size_t(i) + 1] - d[size_t(i)])));
                for (int i = z.loopStart; i < z.loopStart + 40; ++i) local = std::max(local, double(std::abs(d[size_t(i) + 1] - d[size_t(i)])));
                const double jump = std::abs(d[size_t(z.loopStart)] - d[size_t(z.loopEnd) - 1]);
                check(jump <= local * 1.6 + 1e-4, where + ": loop joins smoothly (jump " + std::to_string(jump) + " vs " + std::to_string(local) + ")");
            }
            // tuning
            const double f = 440.0 * std::exp2((z.root + (w.card() ? 0 : 12 * WaveBank::presetOctave(n - 1)) - 69) / 12.0);   // some sound an octave off the key
            double got = 0;
            if ((sustainedPitched.count(n) || pluckedPitched.count(n)) && z.loopStart >= 0) got = pitchOf(z.data, size_t(z.loopStart), std::min<size_t>(size_t(z.loopEnd - z.loopStart) / 2, 6000), f);
            else if (pluckedPitched.count(n) && f < 2500) got = pitchOf(z.data, size_t(0.03 * rom::kRate), 4000, f);
            if (got > 0) {
                const double cents = 1200 * std::log2(got / f);
                const double allowed = n == 1 ? 30.0 : 12.0;           // the piano's stretched partials pull it sharp a little
                if (std::abs(cents) > std::abs(worstCents)) { worstCents = cents; worstWhere = where; }
                check(std::abs(cents) <= allowed, where + ": in tune (" + std::to_string(cents) + " cents)");
            }
        }
    }
    std::printf("%d zones, %d with sustain loops; worst tuning %.1f cents (%s)\n", zones, loops, worstCents, worstWhere.c_str());

    // shaped towards the original: at each zone's root, the attack's and the sustain's brightness (the centre of the
    // band levels, in octaves) and the level over the first 0.64 s, against the measurements
    {
        double atk = 0, sus = 0, lev = 0; int nAtk = 0, nSus = 0, nLev = 0;
        auto centre = [](const std::array<float, rom::kBands>& b) {
            double sw = 0, s = 0;
            for (int i = 0; i < rom::kBands; ++i) { const double p = std::pow(10.0, b[size_t(i)] / 10.0); sw += p; s += p * i / 3.0; }
            return sw > 0 ? s / sw : 0.0;
        };
        for (int n = 1; n <= rom::kWaves; ++n) {
            const auto w = rom::make(n);
            for (const auto& z : w.zones) {
                rom::Profile t, m = rom::measure(z);
                check(rom::targetAt(n, z.root, t), rom::fileName(w, z) + ": has a measurement to be shaped towards");
                if (*std::max_element(t.attack.begin(), t.attack.end()) > -60) { atk += std::abs(centre(m.attack) - centre(t.attack)); ++nAtk; }
                if (*std::max_element(t.sustain.begin(), t.sustain.end()) > -60) { sus += std::abs(centre(m.sustain) - centre(t.sustain)); ++nSus; }
                for (int e = 0; e < 9; ++e) if (t.env[size_t(e)] > -60) { lev += std::abs(m.env[size_t(e)] + rom::kFileGainDb - t.env[size_t(e)]); ++nLev; }
            }
        }
        atk /= std::max(1, nAtk); sus /= std::max(1, nSus); lev /= std::max(1, nLev);
        std::printf("against the original: brightness off by %.2f octaves in the attack, %.2f in the sustain; level by %.1f dB\n", atk, sus, lev);
        check(atk < 0.4 && sus < 0.4 && lev < 3.0, "shaped close to the original's measurements");
    }
    if (temp) fs::remove_all(folder);
    std::printf("%s\n", fails ? "FAILURES" : "all ROM tests passed");
    return fails ? 1 : 0;
}
