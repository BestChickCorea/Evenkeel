// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks the model engines (core/Models.h): every ready-made setting sounds, stays finite and in range, follows its
// pitch and dies away where it should; the inputs (phase modulation, a drive) do what they say; a voice's models go out
// to text and back; and an FM operator or a sample element playing a model sounds, while "Original only" plays the voice
// as the SY77 would. model_test [OUT_DIR]: also writes a WAV of each preset there (C3, 2 seconds).
#include "../core/EvenkeelBank.h"
#include "../core/FmEngine.h"
#include "../core/Models.h"
#include "../core/VoiceFileDisk.h"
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

static double rms(const std::vector<float>& x, size_t a, size_t b) {
    double s = 0; b = std::min(b, x.size());
    for (size_t i = a; i < b; ++i) s += double(x[i]) * x[i];
    return b > a ? std::sqrt(s / double(b - a)) : 0;
}
static float peak(const std::vector<float>& x) { float p = 0; for (float v : x) p = std::max(p, std::fabs(v)); return p; }
static bool finite(const std::vector<float>& x) { for (float v : x) if (!std::isfinite(v)) return false; return true; }
// the pitch: the strongest autocorrelation lag between 40 and 2000 Hz
static double pitchOf(const std::vector<float>& x, size_t a, size_t n, double sr) {
    double best = -1; int lag = 0;
    for (int L = int(sr / 2000); L <= int(sr / 40); ++L) {
        double c = 0, e0 = 0, e1 = 0;
        for (size_t i = a; i < a + n; ++i) { c += double(x[i]) * x[i + size_t(L)]; e0 += double(x[i]) * x[i]; e1 += double(x[i + size_t(L)]) * x[i + size_t(L)]; }
        const double r = c / std::sqrt(e0 * e1 + 1e-20);
        if (r > best + 1e-9) { best = r; lag = L; }
        if (best > 0.93 && r < best - 0.2) break;          // past the first strong peak
    }
    return lag ? sr / lag : 0;
}
static void writeWav(const std::string& path, const std::vector<float>& x, int sr) {
    std::ofstream f(path, std::ios::binary);
    const uint32_t n = uint32_t(x.size()), bytes = n * 2;
    auto u32 = [&](uint32_t v) { f.write((const char*) &v, 4); };
    auto u16 = [&](uint16_t v) { f.write((const char*) &v, 2); };
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8); u32(16); u16(1); u16(1); u32(uint32_t(sr)); u32(uint32_t(sr) * 2); u16(2); u16(16);
    f.write("data", 4); u32(bytes);
    for (float v : x) { const int16_t s = int16_t(std::clamp(v, -1.f, 1.f) * 32767.f); f.write((const char*) &s, 2); }
}

static std::vector<float> renderModel(const ModelSlot& s, float hz, double seconds, float sr = 44100.f, float inAmp = 0.f, float inHz = 0.f) {
    ModelVoice m; m.start(s, sr, hz, 100, 12345);
    std::vector<float> y(size_t(seconds * sr));
    double ph = 0;
    for (auto& v : y) {
        const float in = inAmp != 0.f ? inAmp * float(std::sin(ph)) : 0.f;
        ph += 2 * M_PI * inHz / sr;
        v = m.next(in);
    }
    return y;
}

static std::vector<float> play(FmSynth& s, int note, double hold, double tail, double sr) {
    const int n = int((hold + tail) * sr), block = 256;
    std::vector<float> out(size_t(n), 0.f), g(4 * block);
    s.noteOn(note, 100);
    bool released = false;
    for (int p = 0; p < n; p += block) {
        const int m = std::min(block, n - p);
        std::fill(g.begin(), g.end(), 0.f);
        float* bus[4] = {g.data(), g.data() + block, g.data() + 2 * block, g.data() + 3 * block};
        if (!released && p >= int(hold * sr)) { s.noteOff(note); released = true; }
        s.render(bus, m);
        for (int i = 0; i < m; ++i) out[size_t(p + i)] = bus[0][i] + bus[1][i] + bus[2][i] + bus[3][i];
    }
    return out;
}

int main(int argc, char** argv) {
    const std::string outDir = argc > 1 ? argv[1] : "";
    const float sr = 44100.f;

    // 1. every ready-made setting, at three pitches
    std::printf("%-16s %-10s %7s %7s %8s %8s\n", "preset", "model", "peak", "rms", "pitch", "end");
    for (const auto& p : modelPresets()) {
        ModelSlot s; s.type = p.type; s.set = p.set;
        for (float hz : {65.41f, 261.63f, 1046.5f}) {
            const auto y = renderModel(s, hz, 2.0, sr);
            const std::string id = std::string(p.name) + " at " + std::to_string(int(hz)) + " Hz";
            check(finite(y), id + ": finite");
            const float pk = peak(y);
            check(pk > 0.05f && pk < 2.5f, id + ": peak " + std::to_string(pk) + " in 0.05..2.5");
            check(rms(y, 0, size_t(0.3 * sr)) > 0.005, id + ": sounds at once");
            if (hz == 261.63f) {
                const double f = pitchOf(y, size_t(0.15 * sr), 4096, sr);
                const double cents = f > 0 ? 1200 * std::log2(f / hz) : 9999;
                // (bells' and drums' lowest mode need not be the note; organs' foldback and 16' sit an octave apart)
                const bool tuned = p.type == 1 || (p.type == 4 && p.set[0] != 5) || p.type == 5 || (p.type == 2 && p.set[0] == 0) || (p.type == 3 && (p.set[0] & 7) == 0);
                if (tuned) check(std::fabs(cents) < 40 || std::fabs(std::fabs(cents) - 1200) < 40 || std::fabs(std::fabs(cents) - 1902) < 40,
                                 id + ": pitch " + std::to_string(f) + " Hz");
                std::printf("%-16s %-10s %7.3f %7.3f %8.1f %8.4f\n", p.name, modelName(p.type), pk, rms(y, 0, y.size()), f, rms(y, y.size() - 4410, y.size()));
                if (!outDir.empty()) {
                    std::string fn = p.name; for (auto& c : fn) if (c == ' ') c = '_';
                    writeWav(outDir + "/" + std::string(modelName(p.type)) + "_" + fn + ".wav", y, int(sr));
                }
            }
        }
        if (p.type == 1 || p.type == 3) {                  // plucked and struck die away
            ModelVoice m; m.start(s, sr, 261.63f, 100, 1);
            int n = 0; while (!m.silent() && n < int(sr * 40)) { m.next(); ++n; }
            check(m.silent(), std::string(p.name) + ": dies away within 40 s");
        }
    }

    // 2. the inputs: a drive rings the string and the body at the drive's pitch; phase modulation brightens the others
    {
        ModelSlot s = modelDefault(1);
        s.set[3] = 0x10; s.set[4] = 0x27;                  // a 10 s string, so only the drive keeps it going after the pluck
        const auto y = renderModel(s, 220.f, 3.0, sr, 2.f, 220.f);
        check(finite(y) && peak(y) < 2.5f, "a driven string stays in range");
        check(rms(y, size_t(2.5 * sr), size_t(3 * sr)) > 0.02, "a driven string keeps ringing");
        const auto off = renderModel(s, 220.f, 3.0, sr, 2.f, 311.f);   // a drive far from any of its harmonics
        check(rms(off, size_t(2.5 * sr), size_t(3 * sr)) < rms(y, size_t(2.5 * sr), size_t(3 * sr)) * 0.7, "a string answers a drive at its pitch more");
        ModelSlot md = modelDefault(3); md.set[2] = 200;
        const auto b = renderModel(md, 220.f, 3.0, sr, 3.f, 220.f);
        check(finite(b) && peak(b) < 2.5f && rms(b, size_t(2.5 * sr), size_t(3 * sr)) > 0.02, "a driven body rings, in range");
        for (int t : {2, 4, 5}) {
            const ModelSlot o = modelDefault(t);
            const auto plain = renderModel(o, 220.f, 1.0, sr), pm = renderModel(o, 220.f, 1.0, sr, 2.5f, 440.f);
            check(finite(pm) && peak(pm) < 3.f, std::string(modelName(t)) + " under phase modulation: in range");
            double d = 0; for (size_t i = 0; i < plain.size(); ++i) d += std::fabs(plain[i] - pm[i]);
            check(d / double(plain.size()) > 0.01, std::string(modelName(t)) + " under phase modulation: changes");
        }
    }

    // 3. the text form
    {
        ModMatrix m;
        m.slot[0].source = 1; m.slot[0].dest = 1; m.slot[0].amount = 30;
        m.models.at[0][0] = modelDefault(2);
        m.models.at[2][VoiceModels::kSample] = modelDefault(5);
        m.models.at[3][5] = modelDefault(1); m.models.at[3][5].set[11] = 255;
        const std::string t = matrixToText(m);
        ModMatrix back;
        check(matrixFromText(t, back) && back == m, "models go out to text and back: " + t);
        ModMatrix old;
        check(matrixFromText("1,1,30,0,0", old) && !old.models.any(), "a matrix without models reads with none");
        check(!m.isDefault(), "a matrix with only models isn't empty");
        ModMatrix only; only.models.at[1][2] = modelDefault(3);
        check(!only.isDefault(), "models alone aren't the default");
    }

    // 4. in a voice: an operator, a sample element; "Original only" turns them off
    {
        const auto image = bank::make();
        DiskImage d; std::string err;
        check(DiskImage::parse(image, d, err), "the bank parses");
        const Voice* fm = nullptr; const Voice* wm = nullptr;
        for (const auto& v : d.voices) {
            if (!v.decoded || v.isDrumSet || v.elements.empty()) continue;
            if (!fm && v.elements.size() == 1 && v.elements[0].type == Element::Type::FM) fm = &v;
            if (!wm && v.elements[0].type == Element::Type::WM) wm = &v;
        }
        check(fm && wm, "the bank has an FM voice and a sample voice");
        if (fm && wm) {
            auto waves = WaveBank::standard();
            for (int t = 1; t <= kModelTypes; ++t) {
                Voice v = *fm;
                const Routing r = analyseRouting(v.elements[0].fm);
                const int carrier = r.carriers.empty() ? 1 : r.carriers[0];
                v.matrix.models.at[0][size_t(carrier - 1)] = modelDefault(t);
                FmSynth s; s.setSampleRate(sr); s.setWaveBank(waves.get()); s.setVoice(&v);
                const auto y = play(s, 60, 1.0, 0.5, sr);
                Voice plain = *fm;
                FmSynth s0; s0.setSampleRate(sr); s0.setWaveBank(waves.get()); s0.setVoice(&plain);
                const auto y0 = play(s0, 60, 1.0, 0.5, sr);
                FmSynth s1; s1.setSampleRate(sr); s1.setWaveBank(waves.get()); s1.setVoice(&v); s1.setMatrixBypass(true);
                const auto y1 = play(s1, 60, 1.0, 0.5, sr);
                const std::string id = std::string(fm->name) + " with OP" + std::to_string(carrier) + " a " + modelName(t);
                check(finite(y) && rms(y, 0, size_t(0.8 * sr)) > 0.003 && peak(y) < 4.f, id + ": sounds, in range");
                double dd = 0; for (size_t i = 0; i < y.size(); ++i) dd += std::fabs(y[i] - y0[i]);
                check(dd / double(y.size()) > 1e-4, id + ": differs from the sine");
                check(y1 == y0, id + ": \"Original only\" plays the sine");
                std::printf("%-30s rms %.4f (sine %.4f)\n", id.c_str(), rms(y, 0, size_t(0.8 * sr)), rms(y0, 0, size_t(0.8 * sr)));
            }
            // every operator a model at once (modulators too)
            {
                Voice v = *fm;
                for (int k = 0; k < 6; ++k) v.matrix.models.at[0][size_t(k)] = modelDefault(1 + k % kModelTypes);
                FmSynth s; s.setSampleRate(sr); s.setWaveBank(waves.get()); s.setVoice(&v);
                const auto y = play(s, 48, 1.0, 0.5, sr);
                check(finite(y) && peak(y) < 4.f, "six model operators: finite, in range");
            }
            for (int t = 1; t <= kModelTypes; ++t) {
                Voice v = *wm;
                v.matrix.models.at[0][VoiceModels::kSample] = modelDefault(t);
                FmSynth s; s.setSampleRate(sr); s.setWaveBank(nullptr); s.setVoice(&v);   // (no wave bank: the model needs none)
                const auto y = play(s, 60, 1.0, 0.5, sr);
                const std::string id = std::string(wm->name) + " element 1 a " + modelName(t);
                check(finite(y) && rms(y, 0, size_t(0.8 * sr)) > 0.002 && peak(y) < 4.f, id + ": sounds, in range");
                std::printf("%-30s rms %.4f\n", id.c_str(), rms(y, 0, size_t(0.8 * sr)));
            }
        }
    }

    std::printf("%s\n", fails ? "FAILURES" : "all model tests passed");
    return fails ? 1 : 0;
}
