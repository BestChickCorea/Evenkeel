// SPDX-License-Identifier: AGPL-3.0-or-later
// evk_render: command-line renderer for testing the engine without the plugin.
// usage: evk_render DISK.T05 "Voice Name" [note=60] [velocity=100] [seconds=1.5] [out.wav] [--dry]
// Stereo, through the voice's own effects (unless --dry).
//        evk_render DISK.T05 --list
#include "../core/FmEngine.h"
#include "../core/Effects.h"
#include "StereoWav.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: %s DISK.T0x \"Voice\" [note] [vel] [seconds] [out.wav]\n       %s DISK.T0x --list\n", argv[0], argv[0]); return 1; }
    evk::DiskImage disk; std::string err;
    if (!evk::DiskImage::load(argv[1], disk, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    if (!std::strcmp(argv[2], "--list")) {
        for (auto& v : disk.voices)
            std::printf("%2d  %-10s  %-10s  %s\n", v.slot, v.name.c_str(), v.modeName.c_str(), v.hasFM() ? "FM" : (v.isDrumSet ? "drums" : "sample"));
        return 0;
    }
    const evk::Voice* voice = nullptr;
    for (auto& v : disk.voices) if (v.name == argv[2]) voice = &v;
    if (!voice || !voice->decoded) { std::fprintf(stderr, "No voice named \"%s\" (try --list)\n", argv[2]); return 1; }
    const int note = argc > 3 ? std::atoi(argv[3]) : 60, vel = argc > 4 ? std::atoi(argv[4]) : 100;
    const double secs = argc > 5 ? std::atof(argv[5]) : 1.5;
    const char* out = argc > 6 ? argv[6] : "out.wav";
    const int sr = 44100;
    const bool dry = argc > 7 && !std::strcmp(argv[7], "--dry");
    auto bank = evk::WaveBank::standard();          // sample elements and drum sets use the stand-in waves
    evk::FmSynth synth; synth.setSampleRate(sr); synth.setWaveBank(bank.get()); synth.setVoice(voice);
    evk::EffectRack fx; fx.prepare(sr, 256);
    evk::EffectSettings es = voice->effects;
    if (dry) es.mode = 0;
    fx.set(es);
    const size_t total = size_t((secs + 2.5) * sr), gate = size_t(secs * sr);
    std::vector<float> L(total, 0.f), R(total, 0.f), g(4 * 256), o(4 * 256);
    synth.noteOn(note, vel);
    double dryss = 0, wetss = 0;
    for (size_t p = 0; p < total; p += 256) {
        const int n = int(std::min<size_t>(256, total - p));
        if (p <= gate && gate < p + 256) synth.noteOff(note);
        std::fill(g.begin(), g.end(), 0.f);
        float* bus[4] = {g.data(), g.data() + 256, g.data() + 512, g.data() + 768};
        synth.render(bus, n);
        fx.process(bus, o.data(), o.data() + 256, o.data() + 512, o.data() + 768, n);
        for (int i = 0; i < n; ++i) {
            L[p + size_t(i)] = o[size_t(i)] + o[size_t(512 + i)];
            R[p + size_t(i)] = o[size_t(256 + i)] + o[size_t(768 + i)];
            const float d = bus[0][i] + bus[2][i] + bus[1][i] + bus[3][i];
            dryss += double(d) * d * 0.5; wetss += double(L[p + size_t(i)]) * L[p + size_t(i)] + double(R[p + size_t(i)]) * R[p + size_t(i)];
        }
    }
    std::printf("rendered %s note %d vel %d -> %s  effect mode %d: %s / %s, rms dry %.4f with effects %.4f\n", voice->name.c_str(), note, vel, out,
                es.mode, evk::fxTypeName(false, es.mod[0].type).c_str(), evk::fxTypeName(true, es.rev[0].type).c_str(),
                std::sqrt(dryss / total), std::sqrt(wetss / (2.0 * total)));
    writeStereoWav(out, L, R, sr);
    return 0;
}
