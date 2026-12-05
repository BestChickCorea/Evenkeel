// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks Evenkeel's own internal bank: it is a valid SY77 Synth All image, every voice decodes, goes out and back as
// SysEx unchanged, sounds (not silent, not clipping) and stops when released; and reports each voice's loudness,
// brightness and length so the bank can be balanced.
// usage: bank_test [--rom DIR] [--wav FILE] [--write FILE.J01] [--verbose]
//   --rom: play the sample elements from a wave folder (Evenkeel's wave ROM) instead of the quick stand-ins
//   --wav: write a demo (each voice plays a short phrase) to listen to
#include "../core/EvenkeelBank.h"
#include "../core/VoiceFileDisk.h"
#include "../core/SysEx.h"
#include "../core/FmEngine.h"
#include "../core/WmWaves.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace evk;

static int fails = 0;
static void check(bool ok, const std::string& what) { if (!ok) { ++fails; std::printf("FAIL  %s\n", what.c_str()); } }

struct Render { std::vector<float> l, r; };

// one note (or chord) held for `hold` seconds, then released; returns mono (sum of the four group channels)
static std::vector<float> play(const Voice& v, const WaveBank* bank, std::vector<int> notes, int vel, double hold, double tail, double sr = 44100) {
    FmSynth s; s.setSampleRate(sr); s.setWaveBank(bank); s.setVoice(&v);
    const int n = int((hold + tail) * sr), block = 256;
    std::vector<float> out((size_t) n, 0.f), g(4 * block);
    for (int k : notes) s.noteOn(k, vel);
    bool released = false;
    for (int p = 0; p < n; p += block) {
        const int m = std::min(block, n - p);
        std::fill(g.begin(), g.end(), 0.f);
        float* bus[4] = {g.data(), g.data() + block, g.data() + 2 * block, g.data() + 3 * block};
        if (!released && p >= int(hold * sr)) { for (int k : notes) s.noteOff(k); released = true; }
        s.render(bus, m);
        for (int i = 0; i < m; ++i) out[(size_t) (p + i)] = bus[0][i] + bus[1][i] + bus[2][i] + bus[3][i];
    }
    return out;
}

static double rms(const std::vector<float>& x, size_t a, size_t b) {
    double s = 0; b = std::min(b, x.size());
    for (size_t i = a; i < b; ++i) s += double(x[i]) * x[i];
    return b > a ? std::sqrt(s / double(b - a)) : 0;
}

// brightness: the frequency of a sine that changes as fast as this sound does (rms of the slope / rms of the signal)
static double centroid(const std::vector<float>& x, size_t a, size_t n, double sr) {
    if (a + n + 1 > x.size()) return 0;
    double s0 = 0, s1 = 0;
    for (size_t i = a; i < a + n; ++i) { s0 += double(x[i]) * x[i]; const double d = double(x[i + 1]) - x[i]; s1 += d * d; }
    if (s0 <= 1e-20) return 0;
    const double r = std::min(2.0, std::sqrt(s1 / s0));
    return sr / M_PI * std::asin(r / 2.0);
}

static void writeWav(const std::string& path, const std::vector<float>& x, int sr) {
    std::ofstream f(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t bytes = uint32_t(x.size() * 2);
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8); u32(16); u16(1); u16(1); u32((uint32_t) sr); u32((uint32_t) sr * 2); u16(2); u16(16);
    f.write("data", 4); u32(bytes);
    for (float v : x) { const int16_t s = int16_t(std::lround(std::clamp(v, -1.f, 1.f) * 32767)); f.write(reinterpret_cast<const char*>(&s), 2); }
}

int main(int argc, char** argv) {
    std::string romDir, wavOut, writeOut;
    bool verbose = false, calibrate = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--rom" && i + 1 < argc) romDir = argv[++i];
        else if (a == "--wav" && i + 1 < argc) wavOut = argv[++i];
        else if (a == "--write" && i + 1 < argc) writeOut = argv[++i];
        else if (a == "--verbose") verbose = true;
        else if (a == "--calibrate") calibrate = true;
    }
    const auto image = bank::make();
    if (!writeOut.empty()) { std::ofstream(writeOut, std::ios::binary).write(reinterpret_cast<const char*>(image.data()), (std::streamsize) image.size()); }
    DiskImage d; std::string err;
    check(DiskImage::parse(image, d, err), "the bank is a valid SY77 disk image: " + err);
    if (fails) return 1;
    check(d.synthAll, "it is a Synth All image");
    check(d.voices.size() == 64 && d.multis.size() == 16, "64 voices and 16 multis");
    check(d.song.tracks.empty(), "no song");

    std::shared_ptr<const WaveBank> waves = WaveBank::standard();
    if (!romDir.empty()) {
        auto b = std::make_shared<WaveBank>(); std::string rep;
        b->loadFolder(romDir, rep); waves = b;
    }

    int drum = 0;
    std::vector<int> trims;
    std::vector<float> demo;
    std::printf("%-3s %-10s %-11s %6s %6s %7s %6s %6s\n", "#", "voice", "mode", "peak", "level", "bright", "decay", "tail");
    for (int k = 0; k < 64; ++k) {
        const Voice& v = d.voices[(size_t) k];
        const std::string id = "I" + std::to_string(k + 1) + " " + v.name;
        check(v.decoded, id + " decodes");
        if (!v.decoded) continue;
        check(!v.name.empty(), id + " has a name");
        if (v.isDrumSet) ++drum;
        else {
            for (auto& e : v.elements)
                if (e.type == Element::Type::FM) { const auto r = analyseRouting(e.fm); check(!r.carriers.empty(), id + ": an FM element has carriers"); }
        }
        // SysEx: out and back unchanged
        std::vector<uint8_t> syx; std::string why;
        check(voiceToSysEx(d, k, false, syx, why), id + " exports as SysEx: " + why);
        std::vector<std::string> problems;
        const auto back = parseVoiceDumps(syx, &d, problems);
        check(back.size() == 1 && std::equal(back[0].bytes.begin(), back[0].bytes.end(), d.raw.begin() + (long) DiskImage::voiceOffset(k)), id + " imports back unchanged");
        // sound: a held middle C (drums: a few keys), level, brightness, decay, and silence after release
        const double sr = 44100;
        std::vector<int> notes = v.isDrumSet ? std::vector<int>{36, 38, 42} : std::vector<int>{60};
        const auto x = play(v, waves.get(), notes, 100, 1.5, 4.0, sr);
        double pk = 0; for (float s : x) pk = std::max(pk, (double) std::fabs(s));
        double lvl = 0;                          // the loudest half second while the note is held (slow pads fade in)
        for (double t = 0; t + 0.5 <= 1.5; t += 0.1) lvl = std::max(lvl, rms(x, size_t(t * sr), size_t((t + 0.5) * sr)));
        const double bright = centroid(x, size_t(0.05 * sr), 4096, sr);
        // decay: time for the held note to fall 20 dB below its first 50 ms
        const double early = rms(x, 0, size_t(0.05 * sr));
        double decay = 1.5;
        for (double t = 0.05; t < 1.5; t += 0.01) if (rms(x, size_t(t * sr), size_t((t + 0.05) * sr)) < early * 0.1) { decay = t; break; }
        double tail = 4.0;
        for (double t = 1.5; t < 5.4; t += 0.05) if (rms(x, size_t(t * sr), size_t((t + 0.05) * sr)) < 1e-5) { tail = t - 1.5; break; }
        std::printf("%-3d %-10s %-11s %6.3f %6.1f %7.0f %6.2f %6.2f%s\n", k + 1, v.name.c_str(), v.modeName.c_str(), pk,
                    20 * std::log10(std::max(lvl, 1e-9)), bright, decay, tail, pk < 1e-3 ? "  SILENT" : "");
        {   // loudness calibration: the trim (0.75 dB steps) that brings this voice to its target
            const bool decaying = decay < 0.7 || v.isDrumSet;
            const double target = decaying ? -36.0 : -30.0;
            const double now = 20 * std::log10(std::max(lvl, 1e-9));
            trims.push_back(int(std::lround((target - now) / 0.75)));
        }
        check(pk > 1e-3, id + " sounds");
        check(pk < 1.0, id + " doesn't clip on one note");
        check(tail < 4.0, id + " falls silent after release");
        if (v.isDrumSet)   // a drum set plays on every key, C1-C6, as the SY77's do
            for (int n = 36; n <= 96; ++n) {
                const auto k = play(v, waves.get(), {n}, 100, 0.2, 0.1, sr);
                double kp = 0; for (float s : k) kp = std::max(kp, (double) std::fabs(s));
                check(kp > 1e-3, id + ": key " + std::to_string(n) + " sounds");
            }
        if (!wavOut.empty()) {
            // demo: the voice's name is its slot; a short phrase (drums: a beat)
            std::vector<float> ph;
            if (v.isDrumSet) {
                const int pat[16] = {36, 42, 38, 42, 36, 36, 38, 42, 36, 42, 38, 46, 36, 42, 38, 49};
                for (int st = 0; st < 16; ++st) { auto s = play(v, waves.get(), {pat[st]}, 100, 0.12, 0.08, sr); ph.insert(ph.end(), s.begin(), s.end()); }
            } else {
                const bool low = v.name.find("Bass") != std::string::npos || v.name.find("Bs") != std::string::npos;
                const int base = low ? 36 : 60;
                for (int nn : {0, 4, 7}) { auto s = play(v, waves.get(), {base + nn}, 96, 0.28, 0.02, sr); ph.insert(ph.end(), s.begin(), s.end()); }
                auto c = play(v, waves.get(), low ? std::vector<int>{base, base + 7} : std::vector<int>{base, base + 4, base + 7, base + 12}, 90, 0.9, 1.0, sr);
                ph.insert(ph.end(), c.begin(), c.end());
            }
            demo.insert(demo.end(), ph.begin(), ph.end());
            demo.insert(demo.end(), size_t(0.25 * sr), 0.f);
        }
        (void) verbose;
    }
    check(drum == 1, "one drum set");
    {   // drum keys ignore the release; a looping wave (a roll) fades out 3 s after the strike (measured, 0.27.16)
        for (const auto& v : d.voices) if (v.isDrumSet)
            for (int n : {64, 74}) {
                const auto x = play(v, waves.get(), {n}, 100, 0.5, 4.5, 44100);
                const double held = rms(x, size_t(0.2 * 44100), size_t(0.45 * 44100)), after = rms(x, size_t(4.2 * 44100), size_t(4.7 * 44100));
                check(held > 1e-4 && after < held * 0.01, "drum key " + std::to_string(n) + " (a roll) has stopped 4 s after the strike");
            }
    }
    if (calibrate) {
        std::printf("trim changes (add to kTrim):\n{");
        for (size_t i = 0; i < trims.size(); ++i) std::printf("%d%s", trims[i], i + 1 < trims.size() ? ", " : "}\n");
    }
    for (auto& m : d.multis) check(!m.name.empty(), "multi " + std::to_string(m.number) + " has a name");
    // factory set (service manual, test 48): internal pans I1-I32 are copies of presets P1-P32; system settings
    for (int p = 0; p < 32; ++p) {
        const PanMemory& a = d.pans[p]; const PanMemory& b = presetPan(p);
        std::string an = a.name; while (!an.empty() && an.back() == ' ') an.pop_back();
        bool same = an == b.name.substr(0, 10) && a.source == b.source && a.depth == b.depth && a.hold == b.hold && a.loop == b.loop;
        for (int i = 0; i < 4; ++i) same &= a.R[i] == b.R[i];
        for (int i = 0; i < 5; ++i) same &= a.L[i] == b.L[i];
        for (int i = 0; i < 2; ++i) same &= a.RR[i] == b.RR[i] && a.RL[i] == b.RL[i];
        check(same, "pan memory I" + std::to_string(p + 1) + " is a copy of P" + std::to_string(p + 1));
    }
    const uint8_t factory[14] = {0x40, 0x40, 0, 0, 13, 65, 1, 0, 16, 1, 17, 0, 1, 1};
    check(std::equal(factory, factory + 14, image.begin() + 0x48), "system settings are the SY77's factory set");
    if (!wavOut.empty()) {
        double pk = 0; for (float s : demo) pk = std::max(pk, (double) std::fabs(s));
        for (auto& s : demo) s = float(s / std::max(pk, 1e-9) * 0.89);   // -1 dBFS
        writeWav(wavOut, demo, 44100);
        std::printf("demo written: %s (%.0f s)\n", wavOut.c_str(), demo.size() / 44100.0);
    }
    std::printf("%s\n", fails ? "FAILURES" : "all bank tests passed");
    return fails ? 1 : 0;
}
