// SPDX-License-Identifier: AGPL-3.0-or-later
// evk_song: renders the song on a disk to a WAV file through the 16-part engine.
// usage: evk_song DISK.T0x out.wav [multi=1] [seconds=all] [tempo=from disk]
// Stereo, through the multi's effects.
#include "../core/PartRack.h"
#include "../core/SongPlayer.h"
#include "../core/Effects.h"
#include "StereoWav.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: %s DISK.T0x out.wav [multi=1] [seconds] [tempo]\n", argv[0]); return 1; }
    evk::DiskImage disk; std::string err;
    if (!evk::DiskImage::load(argv[1], disk, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    if (disk.song.empty()) { std::fprintf(stderr, "No song on this disk.\n"); return 1; }
    const int multi = argc > 3 ? std::clamp(std::atoi(argv[3]), 1, 16) : 1;
    const double tempo = argc > 5 ? std::atof(argv[5]) : disk.song.tempoGuess;
    const double songSecs = disk.song.lengthTicks / double(evk::Song::ppq) * 60.0 / tempo;
    const double secs = argc > 4 ? std::min(std::atof(argv[4]), songSecs) : songSecs;
    const int sr = 44100, block = 512;

    evk::PartRack rack; rack.setSampleRate(sr);
    // sample voices and drum sets: stand-in waves, or your own samples from the folder in EVK_WAVES
    std::shared_ptr<const evk::WaveBank> bank = evk::WaveBank::standard();
    if (const char* folder = std::getenv("EVK_WAVES")) {
        auto mine = std::make_shared<evk::WaveBank>();
        std::string report;
        mine->loadFolder(folder, report);
        std::printf("Waves from %s: %s\n", folder, report.c_str());
        bank = mine;
    }
    rack.setWaveBank(bank.get());
    rack.assignFromMulti(disk, disk.multis[size_t(multi - 1)]);
    std::printf("Multi %d \"%s\", tempo %.0f, %.1f s\n", multi, disk.multis[size_t(multi - 1)].name.c_str(), tempo, secs);
    for (const auto& t : disk.song.tracks) {
        const auto& p = rack.part(t.number);
        std::printf("  track %2d  %5d notes  %-10s %s\n", t.number + 1, t.notes, p.voice ? p.voice->name.c_str() : "-",
                    p.status == evk::PartRack::Status::Playable ? "plays" : p.reason.c_str());
    }
    const auto& fxs = disk.multis[size_t(multi - 1)].effects;
    std::printf("Effects: mode %d, %s / %s / %s / %s\n", fxs.mode, evk::fxTypeName(false, fxs.mod[0].type).c_str(), evk::fxTypeName(false, fxs.mod[1].type).c_str(),
                evk::fxTypeName(true, fxs.rev[0].type).c_str(), evk::fxTypeName(true, fxs.rev[1].type).c_str());
    evk::EffectRack fx; fx.prepare(sr, block); fx.set(fxs);
    evk::SongPlayer player; player.setSong(&disk.song); player.play();
    const size_t total = size_t((secs + 3.0) * sr) / block * block;
    std::vector<float> L(total, 0.f), R(total, 0.f), g(4 * block), o(4 * block);
    std::vector<evk::SeqEvent> ev;
    for (size_t pos = 0; pos + block <= total; pos += block) {
        ev.clear();
        if (pos >= size_t(secs * sr) && player.isPlaying()) player.stop();
        player.process(block, sr, tempo, ev);
        std::fill(g.begin(), g.end(), 0.f);
        float* bus[4] = {g.data(), g.data() + block, g.data() + 2 * block, g.data() + 3 * block};
        rack.render(ev, bus, block);
        fx.process(bus, o.data(), o.data() + block, o.data() + 2 * block, o.data() + 3 * block, block);
        for (int i = 0; i < block; ++i) { L[pos + size_t(i)] = o[size_t(i)] + o[size_t(2 * block + i)]; R[pos + size_t(i)] = o[size_t(block + i)] + o[size_t(3 * block + i)]; }
    }
    float peak = 1e-9f; double ss = 0;
    for (size_t i = 0; i < total; ++i) { peak = std::max({peak, std::fabs(L[i]), std::fabs(R[i])}); ss += 0.5 * (double(L[i]) * L[i] + double(R[i]) * R[i]); }
    std::printf("peak %.3f rms %.4f\n", peak, std::sqrt(ss / total));
    writeStereoWav(argv[2], L, R, sr, true);
    return 0;
}
