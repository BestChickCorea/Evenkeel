// SPDX-License-Identifier: AGPL-3.0-or-later
#include "SysEx.h"
#include <cstring>

namespace evk {

namespace {
// elements per voice mode (0-9); 10 = drum set
const int kBlocks[10] = {1, 2, 4, 1, 2, 1, 2, 4, 2, 4};
const char* kLayout[10] = {"F", "FF", "FFFF", "F", "FF", "W", "WW", "WWWW", "FW", "FFWW"};

// A signed offset stored on disk as offset binary (0 = 0x80), sent as two bytes: bit 7, then the low 7 bits.
void pair(std::vector<uint8_t>& o, uint8_t diskByte) { o.push_back(uint8_t(diskByte >> 7)); o.push_back(uint8_t(diskByte & 0x7F)); }

void fmOp(std::vector<uint8_t>& o, const uint8_t* b) {
    o.insert(o.end(), b, b + 18);                               // rates, levels, loop, hold, L0, scaling, sensitivities
    o.push_back(0);                                             // reserved
    const int a0 = b[19] & 15, a1 = b[19] >> 4;
    o.push_back(uint8_t((a1 >> 3) & 1));                        // algorithm sources: MSB, then low 7 bits
    o.push_back(uint8_t(((a1 & 7) << 4) | a0));
    o.insert(o.end(), b + 20, b + 25);                          // destination/accumulator, input levels, correction, wave, mode bits
    o.push_back(uint8_t(b[25] >> 7)); o.push_back(uint8_t(b[25] & 0x7F));   // phase sync, initial phase
    o.push_back(b[26]); o.push_back(b[27]);                     // detune, level
    o.insert(o.end(), b + 28, b + 32);                          // break points
    for (int i = 32; i < 36; ++i) pair(o, b[i]);                // break-point offsets
    o.push_back(b[36]); o.push_back(b[37]); o.push_back(b[38]); // rate velocity, coarse, fine
}

void filter29(std::vector<uint8_t>& o, const uint8_t* b) {
    o.insert(o.end(), b, b + 21);
    for (int i = 21; i < 25; ++i) pair(o, b[i]);
}

void fmElement(std::vector<uint8_t>& o, const uint8_t* e) {
    for (int i = 0; i < 6; ++i) fmOp(o, e + 39 * i);
    o.insert(o.end(), e + 234, e + 260);
    filter29(o, e + 260); filter29(o, e + 285);
    o.insert(o.end(), e + 310, e + 313);
}

void wmElement(std::vector<uint8_t>& o, const uint8_t* e) {
    o.push_back(e[0]); o.push_back(uint8_t(e[1] >> 7)); o.push_back(uint8_t(e[1] & 0x7F));
    for (int i = 2; i < 26; ++i) o.push_back(i == 25 ? 0 : e[i]);   // byte 25 reserved
    filter29(o, e + 26); filter29(o, e + 51);
    o.insert(o.end(), e + 76, e + 79);
    o.insert(o.end(), e + 79, e + 92);                          // EG mode, rates, levels, rate scaling, break points
    for (int i = 92; i < 96; ++i) pair(o, e[i]);                // level offsets
    o.insert(o.end(), e + 96, e + 99);
}
}

bool voiceToSysEx(const DiskImage& d, int k, bool editBuffer, std::vector<uint8_t>& out, std::string& reason) {
    out.clear();
    if (k < 0 || k >= 64) { reason = "no such voice"; return false; }
    const size_t off = DiskImage::voiceOffset(k), size = DiskImage::voiceSize(k);
    if (off + size > d.raw.size()) { reason = "beyond the end of the disk"; return false; }
    const std::vector<uint8_t> rec = d.hwRecord(k);         // as an SY77 slot holds it (a grown A-C voice is cut to fit)
    const uint8_t* r = rec.data();
    const int mode = r[0];
    std::vector<uint8_t> pay;
    if (mode == 10) {                                           // drum set: common, then 61 keys
        // common bytes 40-63 go as they are: the manual's drum-set table says $00, but the synth's own dump of P2's drum
        // sets (0.27.6) carries the record's values, and drum sets sent with zeros there played silent
        pay.assign(r, r + 66);
        for (int i = 0; i < 61; ++i) {
            const uint8_t* e = r + 66 + 7 * i;
            pay.push_back(e[0]); pay.push_back(e[1]); pay.push_back(uint8_t(e[2] >> 7)); pay.push_back(uint8_t(e[2] & 0x7F));
            pay.push_back(e[3]); pay.push_back(e[4]); pay.push_back(e[5]); pay.push_back(e[6]);
        }
    } else if (mode >= 0 && mode < 10) {
        pay.assign(r, r + 66);                                  // (byte 62 too: the synth's own dumps carry it, 1 or 3)
        for (int i = 0; i < kBlocks[mode]; ++i) pay.insert(pay.end(), r + 66 + 9 * i, r + 75 + 9 * i);
        size_t p = k < 48 ? 84 : 102;
        for (const char* t = kLayout[mode]; *t; ++t) {
            if (*t == 'F') { fmElement(pay, r + p); p += 313; }
            else { wmElement(pay, r + p); p += 99; }
        }
    } else {
        reason = "empty slot";
        return false;
    }
    for (uint8_t x : pay) if (x > 0x7F) { reason = "data out of range for MIDI"; return false; }
    std::vector<uint8_t> body = {'L', 'M', ' ', ' ', '8', '1', '0', '1', 'V', 'C'};
    body.resize(body.size() + 14, 0);
    body.push_back(editBuffer ? 0x7F : 0x00);
    body.push_back(editBuffer ? 0x00 : uint8_t(k));
    body.insert(body.end(), pay.begin(), pay.end());
    const size_t bc = body.size();
    int sum = 0;
    for (uint8_t x : body) sum += x;
    out = {0xF0, 0x43, 0x00, 0x7A, uint8_t((bc >> 7) & 0x7F), uint8_t(bc & 0x7F)};
    out.insert(out.end(), body.begin(), body.end());
    out.push_back(uint8_t((-sum) & 0x7F));
    out.push_back(0xF7);
    return true;
}

bool multiToSysEx(const DiskImage& d, int m, std::vector<uint8_t>& out) {
    constexpr size_t kMulti0 = 0x1000, kMultiSize = 170;
    if (m < 0 || m > 15 || d.raw.size() < kMulti0 + kMultiSize * size_t(m + 1)) return false;
    std::vector<uint8_t> body = {'L', 'M', ' ', ' ', '8', '1', '0', '1', 'M', 'U'};
    body.resize(body.size() + 15, 0);
    body.push_back(uint8_t(m));
    const uint8_t* r = d.raw.data() + kMulti0 + kMultiSize * size_t(m);
    for (size_t i = 0; i < kMultiSize; ++i) { if (r[i] > 0x7F) return false; body.push_back(r[i]); }
    int sum = 0;
    for (uint8_t x : body) sum += x;
    const size_t bc = body.size();
    out = {0xF0, 0x43, 0x00, 0x7A, uint8_t((bc >> 7) & 0x7F), uint8_t(bc & 0x7F)};
    out.insert(out.end(), body.begin(), body.end());
    out.push_back(uint8_t((-sum) & 0x7F));
    out.push_back(0xF7);
    return true;
}

std::vector<uint8_t> songMemorySysEx(const DiskImage& d) {
    constexpr size_t kSeq0 = 0x10800, kBlock = 512;
    if (d.raw.size() <= kSeq0 + 16 || std::memcmp(d.raw.data() + kSeq0, "COM-KSEQ", 8) != 0) return {};
    static const char* hexd = "0123456789ABCDEF";
    // The synth's memory keeps the song header 2 bytes shorter than the disk does: the disk's bytes 0x20-0x21 aren't
    // there, so the name starts at 0x20 and the track flags sit at 0x28 (the synth rewrites them there itself). Found
    // in 0.27.3: sent unchanged, every track played on the wrong channel and the synth hung at bar 40. The header is
    // 0xC00 bytes in both; the tracks after it are the same.
    std::vector<uint8_t> out = {0xF0, 0x43, 0x00, 0x0A};
    std::vector<uint8_t> mem(d.raw.begin() + long(kSeq0), d.raw.end());
    if (mem.size() >= 0xC00) {
        mem.erase(mem.begin() + 0x20, mem.begin() + 0x22);
        mem.insert(mem.begin() + 0xBFE, {0xF8, 0xF8});      // what the synth fills unused header bytes with
    }
    for (size_t at = 0; at < mem.size(); at += kBlock) {
        std::vector<uint8_t> blk = {'L', 'M', ' ', ' ', 'K', 'S', 'E', 'Q', ' ', ' '};
        for (size_t i = 0; i < kBlock; ++i) {
            const uint8_t x = at + i < mem.size() ? mem[at + i] : 0;
            blk.push_back(uint8_t(hexd[x >> 4])); blk.push_back(uint8_t(hexd[x & 15]));
        }
        int sum = 0;
        for (uint8_t x : blk) sum += x;
        out.push_back(uint8_t((blk.size() >> 7) & 0x7F)); out.push_back(uint8_t(blk.size() & 0x7F));
        out.insert(out.end(), blk.begin(), blk.end());
        out.push_back(uint8_t((-sum) & 0x7F));
    }
    out.push_back(0xF7);
    return out;
}

std::vector<uint8_t> allVoicesSysEx(const DiskImage& d, int& written, int& skipped) {
    std::vector<uint8_t> all, one;
    written = skipped = 0;
    std::string why;
    for (int k = 0; k < 64; ++k) {
        if (voiceToSysEx(d, k, false, one, why)) { all.insert(all.end(), one.begin(), one.end()); ++written; }
        else ++skipped;
    }
    return all;
}

// ---------------------------------------------------------------- import
namespace {
struct Reader {
    const uint8_t* p; size_t n, at = 0; bool ok = true;
    uint8_t get() { if (at >= n) { ok = false; return 0; } return p[at++]; }
    uint8_t pair() { const uint8_t hi = get(), lo = get(); return uint8_t(((hi & 1) << 7) | (lo & 0x7F)); }
    void copy(uint8_t* to, int count) { for (int i = 0; i < count; ++i) to[i] = get(); }
};

void fmOpIn(Reader& r, uint8_t* b) {
    r.copy(b, 18);
    r.get();                                                    // reserved (disk byte 18 is kept from `fill`)
    const uint8_t hi = r.get(), lo = r.get();
    const int a1 = ((hi & 1) << 3) | ((lo >> 4) & 7), a0 = lo & 15;
    b[19] = uint8_t((a1 << 4) | a0);
    r.copy(b + 20, 5);
    b[25] = r.pair();
    b[26] = r.get(); b[27] = r.get();
    r.copy(b + 28, 4);
    for (int i = 32; i < 36; ++i) b[i] = r.pair();
    b[36] = r.get(); b[37] = r.get(); b[38] = r.get();
}

void filter29In(Reader& r, uint8_t* b) {
    r.copy(b, 21);
    for (int i = 21; i < 25; ++i) b[i] = r.pair();
}

void fmElementIn(Reader& r, uint8_t* e) {
    for (int i = 0; i < 6; ++i) fmOpIn(r, e + 39 * i);
    r.copy(e + 234, 26);
    filter29In(r, e + 260); filter29In(r, e + 285);
    r.copy(e + 310, 3);
}

void wmElementIn(Reader& r, uint8_t* e) {
    e[0] = r.get(); e[1] = r.pair();
    for (int i = 2; i < 26; ++i) { const uint8_t x = r.get(); if (i != 25) e[i] = x; }   // byte 25 reserved (kept)
    filter29In(r, e + 26); filter29In(r, e + 51);
    r.copy(e + 76, 3);
    r.copy(e + 79, 13);
    for (int i = 92; i < 96; ++i) e[i] = r.pair();
    r.copy(e + 96, 3);
}
} // namespace

bool sysExToVoice(const uint8_t* m, size_t len, const uint8_t* fill, ReceivedVoice& out, std::string& reason) {
    static const char sig[] = "LM  8101VC";
    if (len < 6 + 26 + 2 || m[0] != 0xF0 || m[1] != 0x43 || (m[2] & 0xF0) != 0x00 || m[3] != 0x7A || m[len - 1] != 0xF7) {
        reason = "not a voice bulk dump Evenkeel can read"; return false;
    }
    const size_t bc = (size_t(m[4]) << 7) | m[5];
    if (6 + bc + 2 != len) { reason = "the byte count doesn't match the message length"; return false; }
    const uint8_t* body = m + 6;
    if (std::string(reinterpret_cast<const char*>(body), 10) != sig) { reason = "a bulk dump of something other than a voice"; return false; }
    int sum = 0;
    for (size_t i = 0; i < bc; ++i) sum += body[i];
    if (((sum + m[6 + bc]) & 0x7F) != 0) { reason = "checksum error (the dump was damaged in transfer)"; return false; }
    const bool editBuffer = body[24] == 0x7F;
    const int slot = editBuffer ? -1 : body[25];
    if (!editBuffer && (body[24] != 0x00 || slot > 63)) { reason = "a memory other than internal I01-I64"; return false; }
    Reader r{body + 26, bc - 26};
    const int mode = r.p[0];
    // the slot decides the packing; an edit-buffer voice is sized for the larger slots until it's stored
    const int k = slot >= 0 ? slot : 63;
    const size_t size = DiskImage::voiceSize(k);
    std::vector<uint8_t> v(size, 0);
    uint8_t* d = v.data();
    if (fill != nullptr) std::copy(fill, fill + size, v.begin());
    else {
        // what the SY77 leaves in the bytes a dump doesn't carry (as found on 1,800 voices on real disks)
        d[62] = 3;
        if (mode == 10) {
            static const uint8_t drumCommon[24] = {2, 0, 1, 0x40, 12, 0x40, 1, 0, 13, 0x40, 12, 0, 10, 0, 2, 0, 0, 0, 2, 0, 1, 0, 3, 0x7F};
            std::copy(drumCommon, drumCommon + 24, d + 40);
        }
    }
    if (mode == 10) {
        uint8_t common[66]; r.copy(common, 66);
        std::copy(common, common + 66, d);                        // all of it is carried (see voiceToSysEx)
        if (66 + 61 * 7 > size) { reason = "a drum set too big for its slot"; return false; }
        for (int i = 0; i < 61; ++i) {
            uint8_t* e = d + 66 + 7 * i;
            e[0] = r.get(); e[1] = r.get(); e[2] = r.pair();
            e[3] = r.get(); e[4] = r.get(); e[5] = r.get(); e[6] = r.get();
        }
    } else if (mode >= 0 && mode < 10) {
        uint8_t common[66]; r.copy(common, 66);
        std::copy(common, common + 66, d);
        for (int i = 0; i < kBlocks[mode]; ++i) r.copy(d + 66 + 9 * i, 9);
        size_t p = k < 48 ? 84 : 102;
        for (const char* t = kLayout[mode]; *t; ++t) {
            const size_t need = *t == 'F' ? 313 : 99;
            if (p + need > size) { reason = "a voice too big for its memory slot"; return false; }
            if (*t == 'F') fmElementIn(r, d + p); else wmElementIn(r, d + p);
            p += need;
        }
    } else { reason = "an unknown voice mode"; return false; }
    if (!r.ok || r.at != r.n) { reason = "the dump's length doesn't fit its voice mode"; return false; }
    out.slot = slot;
    out.bytes = std::move(v);
    out.name = std::string(reinterpret_cast<const char*>(out.bytes.data()) + 1, 10);   // (voice name: common bytes 1-10)
    while (!out.name.empty() && (out.name.back() == ' ' || out.name.back() == 0)) out.name.pop_back();
    return true;
}

std::vector<ReceivedVoice> parseVoiceDumps(const std::vector<uint8_t>& data, const DiskImage* fillFrom,
                                           std::vector<std::string>& problems, int editBufferSlot) {
    std::vector<ReceivedVoice> got;
    size_t i = 0;
    int n = 0;
    while (i < data.size()) {
        if (data[i] != 0xF0) { ++i; continue; }
        size_t j = i + 1;
        while (j < data.size() && data[j] != 0xF7) ++j;
        if (j >= data.size()) { problems.push_back("a message without its end (F7): the file may be cut short"); break; }
        ++n;
        const uint8_t* m = data.data() + i;
        const size_t len = j - i + 1;
        const bool voiceDump = len > 16 && m[1] == 0x43 && m[3] == 0x7A && std::string(reinterpret_cast<const char*>(m) + 6, 10) == "LM  8101VC";
        if (voiceDump) {
            int target = m[6 + 24] == 0x7F ? editBufferSlot : m[6 + 25];
            const uint8_t* fill = (fillFrom != nullptr && target >= 0 && target < 64
                                   && DiskImage::voiceOffset(target) + DiskImage::voiceSize(target) <= fillFrom->raw.size())
                                  ? fillFrom->raw.data() + DiskImage::voiceOffset(target) : nullptr;
            ReceivedVoice v;
            std::string why;
            if (sysExToVoice(m, len, fill, v, why)) {
                if (v.slot < 0) {
                    if (editBufferSlot < 0) { problems.push_back("message " + std::to_string(n) + ": an edit-buffer voice (no memory slot)"); i = j + 1; continue; }
                    // repack for the chosen slot: decode again as if it had been sent to that slot
                    std::vector<uint8_t> copy(m, m + len);
                    copy[6 + 24] = 0x00; copy[6 + 25] = uint8_t(editBufferSlot);
                    int sum = 0;
                    for (size_t b = 6; b < len - 2; ++b) sum += copy[b];
                    copy[len - 2] = uint8_t((-sum) & 0x7F);
                    if (!sysExToVoice(copy.data(), len, fill, v, why)) { problems.push_back("message " + std::to_string(n) + ": " + why); i = j + 1; continue; }
                }
                got.push_back(std::move(v));
            } else problems.push_back("message " + std::to_string(n) + ": " + why);
        }
        i = j + 1;
    }
    return got;
}

int storeVoices(DiskImage& disk, const std::vector<ReceivedVoice>& voices) {
    int n = 0;
    for (const auto& v : voices) {
        if (v.slot < 0 || v.slot > 63) continue;
        const size_t off = DiskImage::voiceOffset(v.slot), size = DiskImage::voiceSize(v.slot);
        if (off + size > disk.raw.size() || v.bytes.size() != size) continue;
        std::copy(v.bytes.begin(), v.bytes.end(), disk.raw.begin() + long(off));
        disk.wideAt[size_t(v.slot)] = 0;                       // the received voice replaces any grown one
        disk.reparseVoice(v.slot);
        ++n;
    }
    return n;
}

int storeMultiDumps(DiskImage& disk, const std::vector<uint8_t>& data, std::vector<std::string>* names) {
    constexpr size_t kMulti0 = 0x1000, kMultiSize = 170;
    int n = 0;
    size_t i = 0;
    while (i < data.size()) {
        if (data[i] != 0xF0) { ++i; continue; }
        size_t j = i + 1;
        while (j < data.size() && data[j] != 0xF7) ++j;
        if (j >= data.size()) break;
        const uint8_t* m = data.data() + i;
        const size_t len = j - i + 1;
        if (len == 32 + kMultiSize + 2 && m[1] == 0x43 && m[3] == 0x7A && std::memcmp(m + 6, "LM  8101MU", 10) == 0) {
            int sum = 0;
            for (size_t b = 6; b < len - 1; ++b) sum += m[b];
            const int slot = m[31];
            if ((sum & 0x7F) == 0 && slot >= 0 && slot < 16 && disk.raw.size() >= kMulti0 + kMultiSize * size_t(slot + 1)) {
                std::copy(m + 32, m + 32 + kMultiSize, disk.raw.begin() + long(kMulti0 + kMultiSize * size_t(slot)));
                if (names) names->push_back(std::string(reinterpret_cast<const char*>(m + 32), 20));
                ++n;
            }
        }
        i = j + 1;
    }
    if (n) disk.reparseMultis();
    return n;
}

} // namespace evk
