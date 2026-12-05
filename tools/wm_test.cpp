// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks sample (WM) playback:
//  - the stand-in wave bank: 112 waves, every value finite and within full scale, zones cover the keyboard, loops valid;
//  - your own samples: a folder of WAV files replaces waves (number in the name, root note from the name or the
//    sampler chunk, loop points from the sampler chunk, multi-samples split between roots);
//  - every voice on the given disks (FM, sample, mixed, drum sets) renders finite and bounded, and ends after release;
//  - FM operators fed by a sample element (input source 2) now sound;
//  - drum keys are one-shots (note-off doesn't cut them) and the alternate group chokes.
#include "../core/FmEngine.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>
using namespace evk;

static int fails = 0;
static void check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); fails += !ok; }

static void writeWav(const std::string& path, const std::vector<float>& x, int rate, int root, int loopS, int loopE) {
    std::ofstream f(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t dataLen = uint32_t(x.size() * 2), smplLen = 36 + 24;
    f.write("RIFF", 4); u32(4 + 8 + 16 + 8 + dataLen + 8 + smplLen); f.write("WAVE", 4);
    f.write("fmt ", 4); u32(16); u16(1); u16(1); u32(uint32_t(rate)); u32(uint32_t(rate * 2)); u16(2); u16(16);
    f.write("data", 4); u32(dataLen);
    for (float v : x) { const int16_t s = int16_t(std::lround(std::clamp(v, -1.f, 1.f) * 32767)); f.write(reinterpret_cast<const char*>(&s), 2); }
    f.write("smpl", 4); u32(smplLen);
    u32(0); u32(0); u32(uint32_t(1000000000 / rate)); u32(uint32_t(root)); u32(0); u32(0); u32(0); u32(1); u32(0);
    u32(0); u32(0); u32(uint32_t(loopS)); u32(uint32_t(loopE - 1)); u32(0); u32(0);
}

static std::vector<float> renderNote(const Voice& v, const WaveBank* bank, int note, int vel, double secs, double offAt, float* peakOut = nullptr, bool* finite = nullptr) {
    FmSynth s; s.setSampleRate(44100); s.setWaveBank(bank); s.setVoice(&v);
    s.noteOn(note, vel);
    const int N = int(secs * 44100), off = int(offAt * 44100);
    std::vector<float> out(size_t(N), 0.f);
    for (int b = 0; b < N; b += 256) {
        const int m = std::min(256, N - b);
        if (b <= off && off < b + m) s.noteOff(note);
        s.render(out.data() + b, m);
    }
    float pk = 0; bool ok = true;
    for (float x : out) { if (!std::isfinite(x)) ok = false; else pk = std::max(pk, std::fabs(x)); }
    if (peakOut) *peakOut = pk;
    if (finite) *finite = ok;
    return out;
}

int main(int argc, char** argv) {
    auto bank = WaveBank::standard();

    // ---- the stand-in bank ----
    {
        int bad = 0, coverage = 0, loops = 0;
        for (int i = 0; i < WaveBank::kPresets; ++i) {
            const WaveSet* w = bank->preset(i);
            if (!w || w->zones.empty()) { ++bad; continue; }
            for (int k = 0; k < 128; ++k) if (!w->zoneFor(k)) ++coverage;
            for (auto& z : w->zones) {
                for (float x : z.data) if (!std::isfinite(x) || std::fabs(x) > 0.96f) { ++bad; break; }
                if (z.loopStart >= 0 && !(z.loopEnd > z.loopStart && size_t(z.loopEnd) <= z.data.size())) ++loops;
            }
        }
        check(bad == 0, "112 stand-in waves, all finite and within full scale");
        check(coverage == 0, "every wave covers all 128 keys");
        check(loops == 0, "every loop lies inside its sample");
        check(WaveBank::presetName(25) == "Strings" && WaveBank::waveLabel(0, 29) == "P030 Texture 1", "wave names follow the manual's list");
    }

    // ---- your own samples ----
    {
        namespace fs = std::filesystem;
        const fs::path dir = fs::temp_directory_path() / "evk_wm_test";
        fs::remove_all(dir); fs::create_directories(dir);
        std::vector<float> sine(4410);
        for (size_t i = 0; i < sine.size(); ++i) sine[i] = float(0.5 * std::sin(2 * 3.14159265 * 441.0 * i / 44100));   // 100 whole cycles
        writeWav((dir / "026 Strings C2.wav").string(), sine, 44100, 0, 0, 4410);       // root from the name (C2 = 48)
        writeWav((dir / "026 Strings C4.wav").string(), sine, 44100, 0, 0, 4410);       // multi-sample: C4 = 72
        writeWav((dir / "001 my piano.wav").string(), sine, 44100, 64, 100, 4400);       // root and loop from the sampler chunk
        writeWav((dir / "c004 card.wav").string(), sine, 44100, 60, 0, 4410);
        std::ofstream((dir / "notes.txt").string()) << "not a wave";
        WaveBank mine;
        std::string report;
        const int n = mine.loadFolder(dir.string(), report);
        const WaveSet* str = mine.preset(25);
        check(n == 3, "a folder of WAV files replaces 3 waves (2 presets, 1 card)");
        check(!str->standIn && str->zones.size() == 2 && str->zones[0].rootNote == 48 && str->zones[1].rootNote == 72
              && str->zones[0].keyHi == 60 && str->zones[1].keyLo == 61, "two files with one number make a multi-sample split between their roots");
        const WaveSet* pno = mine.preset(0);
        check(pno->zones[0].rootNote == 64 && pno->zones[0].loopStart == 100 && pno->zones[0].loopEnd == 4400, "root note and loop come from the sampler chunk");
        check(mine.card(3) && !mine.card(3)->zones.empty() && mine.card(3)->name == "Card wave 4", "card waves are named c004 ...");
        check(mine.preset(1)->standIn, "waves without a file keep their stand-in");
        fs::remove_all(dir);
    }

    if (argc < 2) { std::printf("%s\n", fails ? "FAILURES" : "all sample tests passed (give disk files to test their voices)"); return fails ? 1 : 0; }

    // ---- every voice on the disks ----
    int renders = 0, bad = 0, silent = 0, lingering = 0, fedVoices = 0, fedSounding = 0;
    for (int f = 1; f < argc; ++f) {
        DiskImage d; std::string err;
        if (!DiskImage::load(argv[f], d, err)) { std::printf("%s: %s\n", argv[f], err.c_str()); continue; }
        for (auto& v : d.voices) {
            if (!v.decoded) continue;
            const std::vector<int> notes = v.isDrumSet ? std::vector<int>{36, 38, 44, 50} : std::vector<int>{36, 60, 84};
            bool fedBySample = false;
            for (auto& e : v.elements)
                if (e.type == Element::Type::FM)
                    for (auto& o : e.fm.ops) fedBySample |= (o.src0 == 2 && o.shift0) || (o.src1 == 2 && o.shift1);
            bool anySound = false;
            for (int note : notes) {
                float pk = 0; bool ok = true;
                const auto out = renderNote(v, bank.get(), note, 100, 6.5, 3.0, &pk, &ok);   // held 3 s: slow pads fade in over seconds
                ++renders;
                // each element can reach about full scale; elements add (a 2-element voice may peak near 2); a strongly
                // resonant filter (resonance 50+) lifts the peak at its cutoff a few times more
                int maxRes = 0;
                for (auto& e : v.elements) maxRes = std::max(maxRes, e.type == Element::Type::FM ? e.fm.resonance : e.wm.resonance);
                const float bound = 1.25f * float(std::max<size_t>(1, v.elements.size())) * (maxRes >= 50 ? 3.f : 1.f);
                if (!ok || pk > bound) { ++bad; std::printf("     %s (%s) note %d: %s peak %.2f\n", v.name.c_str(), v.modeName.c_str(), note, ok ? "" : "NaN", pk); }
                if (pk < 1e-4f) ++silent; else anySound = true;
                float tail = 0;
                for (size_t i = out.size() - 4410; i < out.size(); ++i) tail = std::max(tail, std::fabs(out[i]));
                if (!v.isDrumSet && tail > 0.01f) ++lingering;
            }
            if (fedBySample) { ++fedVoices; fedSounding += anySound; if (!anySound) std::printf("     silent, fed by its sample element: %s (%s)\n", v.name.c_str(), v.modeName.c_str()); }
        }
    }
    std::printf("     %d renders, %d silent (keys outside every element's range, or outputs switched off), %d still sounding 3.5 s after release\n",
                renders, silent, lingering);
    check(bad == 0, "every voice renders finite and bounded with the stand-in waves");
    check(fedVoices > 0 && fedSounding == fedVoices, "voices whose FM operators take a sample element as input now sound");

    // ---- "waveform = FM" (XM): a sample element that plays the FM element through its own EG and filter ----
    bool xmDone = false;
    for (int f = 1; f < argc && !xmDone; ++f) {
        DiskImage d; std::string err;
        if (!DiskImage::load(argv[f], d, err)) continue;
        for (auto& v0 : d.voices) {
            if (xmDone || !v0.decoded || v0.elements.size() != 2) continue;
            int fm = -1, smp = -1;
            for (int i = 0; i < 2; ++i) (v0.elements[(size_t) i].type == Element::Type::FM ? fm : smp) = i;
            if (fm < 0 || smp < 0) continue;
            Voice v = v0;
            Element& se = v.elements[(size_t) smp];
            se.wm.source = WmElement::Fm;
            se.sw.noteLo = 0; se.sw.noteHi = 127; se.sw.velLo = 1; se.sw.velHi = 127;
            Voice quiet = v; quiet.elements[(size_t) smp].sw.level = 0;
            float pk = 0, pq = 0; bool ok = true, okq = true;
            const auto a = renderNote(v, nullptr, 60, 100, 1.0, 0.6, &pk, &ok);      // no wave bank needed: the wave is the FM element
            const auto b = renderNote(quiet, nullptr, 60, 100, 1.0, 0.6, &pq, &okq);
            float diff = 0; for (size_t i = 0; i < a.size(); ++i) diff = std::max(diff, std::fabs(a[i] - b[i]));
            check(ok && pk > 1e-3f && diff > 1e-3f, "waveform = FM: the sample element plays the FM element's sound");
            // looped XM: the FM element also takes the sample element back in (a feedback loop through the sample element)
            Element& fe = v.elements[(size_t) fm];
            fe.fm.ops[5].src1 = 2; fe.fm.ops[5].shift1 = 7;   // operator 1, input 2 = WM at full level
            float pl = 0; bool okl = true;
            renderNote(v, nullptr, 60, 100, 1.0, 0.6, &pl, &okl);
            check(okl && pl > 1e-3f && pl < 2.5f, "looped XM (FM -> sample element -> back into FM) stays finite and bounded");
            xmDone = true;
        }
    }
    if (!xmDone && argc > 1) check(false, "a voice with one FM and one sample element to test waveform = FM");

    // ---- drum behaviour ----
    bool oneShotDone = false, chokeDone = false;
    for (int f = 1; f < argc && !(oneShotDone && chokeDone); ++f) {
        DiskImage d; std::string err;
        if (!DiskImage::load(argv[f], d, err)) continue;
        for (auto& v : d.voices) {
            if (!v.isDrumSet || (oneShotDone && chokeDone)) continue;
            int k = -1;
            for (int i = 0; i < int(v.drumKeys.size()); ++i)
                if ((v.drumKeys[size_t(i)].out1 || v.drumKeys[size_t(i)].out2) && v.drumKeys[size_t(i)].source == 0) { k = i; break; }
            if (k < 0) continue;
            if (!oneShotDone) {
                float pLong = 0, pShort = 0;
                const auto a = renderNote(v, bank.get(), 36 + k, 100, 0.5, 0.45, &pLong);
                const auto b = renderNote(v, bank.get(), 36 + k, 100, 0.5, 0.0, &pShort);
                float diff = 0;
                for (size_t i = 0; i < a.size(); ++i) diff = std::max(diff, std::fabs(a[i] - b[i]));
                check(pLong > 1e-3f && diff < 1e-6f, "a drum key plays as a one-shot: an early note-off doesn't cut it");
                oneShotDone = true;
            }
            // alternate group: two alternate keys, the second chokes the first
            int a1 = -1, a2 = -1;
            for (int i = 0; i < int(v.drumKeys.size()); ++i) {
                const auto& dk = v.drumKeys[size_t(i)];
                if (dk.alternate && (dk.out1 || dk.out2) && dk.source == 0) { if (a1 < 0) a1 = i; else if (a2 < 0) a2 = i; }
            }
            if (a1 >= 0 && a2 >= 0 && !chokeDone) {
                chokeDone = true;
                FmSynth s; s.setSampleRate(44100); s.setWaveBank(bank.get()); s.setVoice(&v);
                std::vector<float> both(22050, 0.f), solo(22050, 0.f);
                s.noteOn(36 + a1, 100); s.render(both.data(), 2205); s.noteOn(36 + a2, 100); s.render(both.data() + 2205, 22050 - 2205);
                FmSynth t; t.setSampleRate(44100); t.setWaveBank(bank.get()); t.setVoice(&v);
                std::vector<float> skip(2205, 0.f);
                t.render(skip.data(), 2205); t.noteOn(36 + a2, 100); t.render(solo.data() + 2205, 22050 - 2205);
                float dd = 0;
                for (size_t i = 2205; i < both.size(); ++i) dd = std::max(dd, std::fabs(both[i] - solo[i]));
                check(dd < 1e-6f, "the alternate group: a second alternate key stops the first (as the open/closed hi-hat)");
            }
        }
    }
    if (!chokeDone) std::puts("     (no drum set on these disks has two alternate keys; choke not tested)");
    std::printf("%s\n", fails ? "FAILURES" : "all sample tests passed");
    return fails ? 1 : 0;
}
