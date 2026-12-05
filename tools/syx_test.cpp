// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks SysEx export: framing, byte count, checksum, 7-bit data, the manual's message lengths per voice mode,
// that an edit shows up in the export, and (given the reference script's output folder) a byte-for-byte match.
// usage: syx_test DISK.T0x ... [--ref DIR]   (DIR/<disk name>/NN_name.syx: reference dumps made separately)
#include "../core/SysEx.h"
#include "../core/Sequence.h"
#include "../core/VoiceParams.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
using namespace evk;

int main(int argc, char** argv) {
    int imported = 0;
    std::map<size_t, int> unsentDiffs;
    std::string ref;
    std::vector<std::string> disks;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--ref") && i + 1 < argc) ref = argv[++i];
        else disks.push_back(argv[i]);
    }
    int fails = 0, checked = 0, compared = 0;
    // lengths of the whole message in the manual's tables (1FM, 2FM, 4FM, 1FM+1WM, 2FM+2WM)
    const std::map<int, size_t> manualLength = {{0, 466}, {3, 466}, {1, 832}, {4, 832}, {2, 1564}, {8, 587}, {9, 1074}};
    for (auto& path : disks) {
        DiskImage d; std::string err;
        if (!DiskImage::load(path, d, err)) { std::printf("%s: %s\n", path.c_str(), err.c_str()); ++fails; continue; }
        const std::string base = std::filesystem::path(path).filename().string();
        for (int k = 0; k < 64; ++k) {
            std::vector<uint8_t> m; std::string why;
            if (!voiceToSysEx(d, k, false, m, why)) continue;
            ++checked;
            const size_t bc = (size_t(m[4]) << 7) | m[5];
            int sum = 0;
            for (size_t i = 6; i < m.size() - 2; ++i) sum += m[i];
            bool sevenBit = true;
            for (size_t i = 1; i + 1 < m.size(); ++i) sevenBit &= m[i] < 0x80;
            const int mode = d.voices[size_t(k)].mode;
            const auto ml = manualLength.find(mode);
            if (m.front() != 0xF0 || m.back() != 0xF7 || m[1] != 0x43 || m[3] != 0x7A || bc != m.size() - 8 || ((sum + m[m.size() - 2]) & 0x7F) != 0
                || !sevenBit || std::memcmp(m.data() + 6, "LM  8101VC", 10) != 0 || m[30] != 0 || m[31] != k
                || (ml != manualLength.end() && m.size() != ml->second)) {
                ++fails; std::printf("bad message: %s voice %d (mode %d, %zu bytes)\n", base.c_str(), k + 1, mode, m.size());
            }
            if (!ref.empty()) {
                char prefix[16]; std::snprintf(prefix, sizeof prefix, "%02d_", k + 1);
                for (auto& f : std::filesystem::directory_iterator(std::filesystem::path(ref) / base)) {
                    const std::string fn = f.path().filename().string();
                    if (fn.rfind(prefix, 0) != 0) continue;
                    std::ifstream in(f.path(), std::ios::binary);
                    std::vector<uint8_t> want((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                    ++compared;
                    if (want != m) { ++fails; std::printf("differs from the reference: %s %s\n", base.c_str(), fn.c_str()); }
                }
            }
        }
        // an edit reaches the export, and the edit-buffer form addresses the buffer
        for (int k = 0; k < 64; ++k) {
            const Voice& v = d.voices[size_t(k)];
            if (!v.hasFM()) continue;
            int ei = 0; while (v.elements[size_t(ei)].type != Element::Type::FM) ++ei;
            const ParamDef& cut = allParams()[size_t(findParam("f1Cutoff"))];
            int c0 = 0; getParam(d, k, ei, cut, c0);
            std::vector<uint8_t> before, after, buf; std::string why;
            voiceToSysEx(d, k, false, before, why);
            setParam(d, k, ei, cut, c0 == 50 ? 51 : 50);
            voiceToSysEx(d, k, false, after, why);
            voiceToSysEx(d, k, true, buf, why);
            int diffs = 0;
            for (size_t i = 0; i < before.size(); ++i) diffs += before[i] != after[i];
            if (diffs != 2 || buf[30] != 0x7F || buf[31] != 0) { ++fails; std::printf("edit not exported as expected (%d bytes differ)\n", diffs); }   // the value and the checksum
            d.revertVoice(k);
            break;
        }
        int written = 0, skipped = 0;
        const auto all = allVoicesSysEx(d, written, skipped);
        if (written + skipped != 64 || all.empty()) { ++fails; std::puts("whole-disk export wrong"); }
        // import: every exported voice comes back byte for byte; with nothing to fill from, only bytes a dump
        // doesn't carry may differ (counted, by offset within the voice)
        {
            std::vector<std::string> problems;
            const auto back = parseVoiceDumps(all, &d, problems);
            if (!problems.empty() || int(back.size()) != written) { ++fails; std::printf("import: %zu of %d voices back, %zu problems%s%s\n", back.size(), written, problems.size(), problems.empty() ? "" : ": ", problems.empty() ? "" : problems[0].c_str()); }
            for (const auto& v : back) {
                const uint8_t* orig = d.raw.data() + DiskImage::voiceOffset(v.slot);
                if (!std::equal(v.bytes.begin(), v.bytes.end(), orig)) { ++fails; std::printf("import: voice %d (%s) differs from the disk\n", v.slot + 1, v.name.c_str()); }
                ++imported;
            }
            std::vector<std::string> p2;
            DiskImage fresh = d;                       // the same voices put into empty memory: the SY77 sees the same voice
            for (const auto& v : parseVoiceDumps(all, nullptr, p2)) {
                const uint8_t* orig = d.raw.data() + DiskImage::voiceOffset(v.slot);
                for (size_t i = 0; i < v.bytes.size(); ++i) if (v.bytes[i] != orig[i]) ++unsentDiffs[i];
                storeVoices(fresh, {v});
                std::vector<uint8_t> a1, a2; std::string w1, w2;
                voiceToSysEx(d, v.slot, false, a1, w1); voiceToSysEx(fresh, v.slot, false, a2, w2);
                if (a1 != a2) { ++fails; std::printf("import into empty memory: voice %d exports differently\n", v.slot + 1); }
                if (fresh.voices[size_t(v.slot)].name != d.voices[size_t(v.slot)].name) { ++fails; std::printf("import: voice %d name differs\n", v.slot + 1); }
            }
            // a damaged dump is refused, not half-read
            if (!all.empty()) {
                auto bad = all; bad[40] ^= 0x01;
                std::vector<std::string> p3;
                const auto got = parseVoiceDumps(bad, &d, p3);
                if (p3.empty() || int(got.size()) != written - 1) { ++fails; std::puts("import: a damaged dump wasn't refused"); }
            }
        }
    }
    // multis and the song memory, as the synth's own bulk dump carries them (both checked byte for byte against a real
    // SY77 dump in 0.27.5): each block's checksum adds up, and the song's hex text reads back as the disk's bytes
    for (auto& path : disks) {
        DiskImage d; std::string err;
        if (!DiskImage::load(path, d, err)) continue;
        for (int m = 0; m < 16; ++m) {
            std::vector<uint8_t> mu;
            bool sendable = true;                     // (a never-used multi slot can hold bytes MIDI can't carry: not sent)
            for (size_t i = 0; i < 170; ++i) sendable = sendable && d.raw[0x1000 + 170 * size_t(m) + i] < 0x80;
            if (!sendable) { if (multiToSysEx(d, m, mu)) { ++fails; std::puts("an unsendable multi was sent"); } continue; }
            if (!multiToSysEx(d, m, mu) || mu.size() != 204 || mu[31] != m) { ++fails; std::printf("%s: multi %d message wrong\n", path.c_str(), m + 1); continue; }
            int sum = 0; for (size_t i = 6; i + 1 < mu.size(); ++i) sum += mu[i];
            if ((sum & 0x7F) != 0 || std::memcmp(mu.data() + 32, d.raw.data() + 0x1000 + 170 * size_t(m), 170) != 0) { ++fails; std::printf("%s: multi %d bytes\n", path.c_str(), m + 1); }
        }
        // the song parse against the synth's own playback of COREA 1 (0.27.3): long rests (0xBn) and gates (in 4s)
        if (path.find("COREA_1") != std::string::npos) {
            int good = 0;
            for (const auto& t : d.song.tracks) {
                uint32_t last = 0, firstGate = 0;
                for (const auto& ev : t.events) if (ev.kind == SongEvent::Note) { if (!last && !firstGate) firstGate = ev.gate; last = ev.tick; }
                if ((t.number == 0 || t.number == 1 || t.number == 8 || t.number == 14) && last == 25464) ++good;
                if (t.number == 3 && firstGate == 12) ++good;        // the synth played track 4's first note 12 ticks
            }
            // the pattern track (P8, [P1] x4, P4, [P1] x5, P5 on the synth): 131 notes
            int chainNotes = 0;
            for (const auto& x : Sequence::fromDisk(d.song).expandChain()) chainNotes += x.kind == TrackEvent::Note;
            if (chainNotes == 131) ++good;
            if (good != 6) { ++fails; std::printf("%s: song timing (%d of 6)\n", path.c_str(), good); }
        }
        const auto song = songMemorySysEx(d);
        if (d.synthAll) { if (!song.empty()) { ++fails; std::puts("a Synth All file has no song memory to send"); } continue; }
        if (song.empty()) { ++fails; std::printf("%s: no song memory\n", path.c_str()); continue; }
        // expected: the disk's sequencer part in the memory's layout (disk bytes 0x20-0x21 dropped, header padded with F8)
        std::vector<uint8_t> mem(d.raw.begin() + 0x10800, d.raw.end());
        mem.erase(mem.begin() + 0x20, mem.begin() + 0x22); mem.insert(mem.begin() + 0xBFE, {0xF8, 0xF8});
        if (mem[0x28] != d.raw[0x1082A] || mem[0x2A] != d.raw[0x1082C] || mem[0xC00] != d.raw[0x11400]) { ++fails; std::printf("%s: song memory layout\n", path.c_str()); }
        size_t p = 4, at = 0; bool ok = song[0] == 0xF0 && song[3] == 0x0A && song.back() == 0xF7;
        while (ok && p + 1 < song.size()) {
            const size_t cnt = size_t(song[p] << 7 | song[p + 1]);
            int sum = 0; for (size_t i = p + 2; i <= p + 2 + cnt; ++i) sum += song[i];
            ok = cnt == 1034 && (sum & 0x7F) == 0 && std::memcmp(song.data() + p + 2, "LM  KSEQ  ", 10) == 0;
            for (size_t k = 0; ok && k < 512 && at + k < mem.size(); ++k) {
                const char h[3] = {char(song[p + 12 + 2 * k]), char(song[p + 13 + 2 * k]), 0};
                ok = uint8_t(std::strtol(h, nullptr, 16)) == mem[at + k];
            }
            p += 2 + cnt + 1; at += 512;
        }
        if (!ok || at < mem.size()) { ++fails; std::printf("%s: song memory message wrong\n", path.c_str()); }
    }
    std::printf("imported %d voices back byte for byte; bytes a dump doesn't carry that held something on disk:", imported);
    int shown = 0;
    for (auto& [off, n] : unsentDiffs) if (shown++ < 24) std::printf(" %zu(x%d)", off, n);
    std::printf("%s\n", unsentDiffs.empty() ? " none" : "");
    std::printf("%d voice dumps checked, %d compared byte for byte with the reference, %s\n", checked, compared,
                fails ? "FAILURES" : "all SysEx tests passed");
    return fails ? 1 : 0;
}
