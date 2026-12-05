// SPDX-License-Identifier: AGPL-3.0-or-later
#include "VoiceFileDisk.h"
#include "VoiceJobs.h"
#include "Utf8Path.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

namespace evk {

bool realPresetTuning(int preset, float pitch[128]);   // PresetData.cpp

namespace {
constexpr size_t VOICE_A = 0x2000, SIZE_A = 720;
constexpr size_t VOICE_B = 0xA800, SIZE_B = 1376;
constexpr size_t FM_SZ = 313, WM_SZ = 99;

// element layout per mode: F = FM, W = WM
const char* modeLayout(int m) {
    switch (m) {
        case 0: case 3: return "F";
        case 1: case 4: return "FF";
        case 2: return "FFFF";
        case 5: return "W";
        case 6: return "WW";
        case 7: return "WWWW";
        case 8: return "FW";
        case 9: return "FFWW";
        default: return nullptr;
    }
}
const char* modeName(int m) {
    static const char* n[] = {"1FM mono", "2FM mono", "4FM mono", "1FM poly", "2FM poly", "1WM poly",
                              "2WM poly", "4WM poly", "1FM+1WM", "2FM+2WM", "drum set"};
    return (m >= 0 && m <= 10) ? n[m] : "unknown";
}
int sm(int v, int bits) {           // sign-magnitude, sign bit at `bits`
    int mag = v & ((1 << bits) - 1);
    return ((v >> bits) & 1) ? -mag : mag;
}
std::string text(const uint8_t* p, size_t n) {
    std::string s(reinterpret_cast<const char*>(p), n);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.pop_back();
    for (auto& c : s) if (static_cast<unsigned char>(c) < 32 || static_cast<unsigned char>(c) > 126) c = '?';
    return s;
}

Operator decodeOp(const uint8_t* b, int number) {
    Operator o;
    o.op = number;
    for (int i = 0; i < 4; ++i) { o.R[i] = b[i]; o.L[i] = b[6 + i]; }
    for (int i = 0; i < 2; ++i) { o.RR[i] = b[4 + i]; o.RL[i] = b[10 + i]; }
    o.SLP = b[12]; o.HT = b[13]; o.L0 = b[14]; o.RS = sm(b[15], 3); o.FAMS = b[16]; o.VSON = sm(b[17], 3);
    o.src0 = b[19] & 15; o.src1 = b[19] >> 4;
    o.dst = b[20] & 3; o.oac0 = (b[20] >> 2) & 3; o.oac1 = (b[20] >> 4) & 1;
    o.shift0 = b[21] & 7; o.shift1 = (b[21] >> 3) & 7;      // low bits = input 1 (checked against the disks)
    o.cor = b[22]; o.pwave = b[23];
    o.fmlpms = (b[24] >> 2) & 7; o.pes = (b[24] >> 1) & 1; o.fpm = b[24] & 1;
    o.koe = b[25] >> 7; o.phase = b[25] & 127; o.fpd = sm(b[26], 4);
    o.tl = b[27];
    for (int i = 0; i < 4; ++i) { o.bp[i] = b[28 + i]; o.egos[i] = int(b[32 + i]) - 128; }
    o.rvsw = b[36]; o.fpc = b[37]; o.fpf = b[38];
    return o;
}

FilterParams decodeFilter(const uint8_t* b) {     // byte 0 = thru/LPF/HPF, byte 2 = EG/LFO/EG-VA (checked against the disks)
    FilterParams p;
    p.mode = std::min<int>(b[0], 2); p.cutoff = b[1]; p.control = std::min<int>(b[2], 2);
    for (int i = 0; i < 4; ++i) p.R[i] = b[3 + i];
    for (int i = 0; i < 2; ++i) p.RR[i] = b[7 + i];
    for (int i = 0; i < 5; ++i) p.L[i] = int(b[9 + i]) - 64;
    for (int i = 0; i < 2; ++i) p.RL[i] = int(b[14 + i]) - 64;
    p.rateScale = sm(b[16], 3);
    for (int i = 0; i < 4; ++i) { p.bp[i] = b[17 + i]; p.os[i] = int(b[21 + i]) - 128; }
    return p;
}

FmElement decodeFm(const uint8_t* s) {
    FmElement e;
    for (int i = 0; i < 6; ++i) e.ops[i] = decodeOp(s + 39 * i, 6 - i);
    const uint8_t* c = s + 234;
    e.algNum = c[0] + 1;
    for (int i = 0; i < 3; ++i) e.pegR[i] = c[1 + i];
    e.pegRR = c[4];
    for (int i = 0; i < 4; ++i) e.pegL[i] = int(c[5 + i]) - 64;
    e.pegRL = int(c[9]) - 64;
    e.pegRange = c[10] & 3; e.pegRateScale = sm(c[11], 3); e.pegVelSw = c[12] & 1;
    e.lfoSpeed = c[13]; e.lfoDelay = c[14]; e.lfoPmd = c[15]; e.lfoAmd = c[16]; e.lfoFmd = c[17]; e.lfoWave = c[18]; e.lfoPhase = c[19];
    e.subWave = c[21]; e.subSpeed = c[22]; e.subMode = c[23] & 1; e.subTime = c[24]; e.subPmd = c[25];
    for (int f = 0; f < 2; ++f) e.filter[f] = decodeFilter(s + 260 + 25 * f);
    e.resonance = s[310]; e.filterVelSens = sm(s[311], 3); e.filterLfoSens = sm(s[312], 3);
    return e;
}

// WM element, 99 bytes (layout worked out early on, checked against every sample element on the disks):
// 0 source, 1 wave, 2 fixed mode, 3 fixed note, 4 fine (+64), 5 PMS, 6-17 pitch EG, 18-24 LFO, 25 reserved,
// 26-50 filter 1, 51-75 filter 2, 76-78 filter common, 79 EG mode, 80-83 R1-R4, 84 RR, 85-86 L2-L3, 87 rate scaling,
// 88-91 break points, 92-95 offsets (+128), 96 velocity sens, 97 rate velocity, 98 AMS.
WmElement decodeWm(const uint8_t* s) {
    WmElement a;
    a.source = std::min<int>(s[0], 2); a.wave = s[1]; a.fixedPitch = s[2] & 1; a.fixedNote = s[3];
    a.fine = int(s[4]) - 64; a.pms = s[5] & 7;
    for (int i = 0; i < 3; ++i) a.pegR[i] = s[6 + i];
    a.pegRR = s[9];
    for (int i = 0; i < 4; ++i) a.pegL[i] = int(s[10 + i]) - 64;
    a.pegRL = int(s[14]) - 64;
    a.pegRange = s[15] & 3; a.pegRateScale = sm(s[16], 3); a.pegVelSw = s[17] & 1;
    a.lfoSpeed = s[18]; a.lfoDelay = s[19]; a.lfoPmd = s[20]; a.lfoAmd = s[21]; a.lfoFmd = s[22]; a.lfoWave = s[23]; a.lfoPhase = s[24];
    for (int f = 0; f < 2; ++f) a.filter[f] = decodeFilter(s + 26 + 25 * f);
    a.resonance = s[76]; a.filterVelSens = sm(s[77], 3); a.filterLfoSens = sm(s[78], 3);
    a.egMode = s[79] & 1;
    for (int i = 0; i < 4; ++i) a.R[i] = s[80 + i];
    a.RR = s[84]; a.L2 = s[85]; a.L3 = s[86]; a.rateScale = sm(s[87], 3);
    for (int i = 0; i < 4; ++i) { a.bp[i] = s[88 + i]; a.os[i] = int(s[92 + i]) - 128; }
    a.velSens = sm(s[96], 3); a.rateVel = s[97] & 1; a.ams = sm(s[98], 3);
    return a;
}

Switches decodeSwitches(const uint8_t* b) {
    Switches w;
    w.level = b[0]; w.detune = sm(b[1], 3); w.noteShift = int(b[2]) - 64;
    w.noteLo = b[3]; w.noteHi = b[4]; w.velLo = b[5]; w.velHi = b[6]; w.panTable = b[7];
    w.microTuning = b[8] & 1; w.out1 = (b[8] >> 1) & 1; w.out2 = (b[8] >> 2) & 1;
    return w;
}
PanMemory decodePan(const uint8_t* b) {     // 27 bytes (MIDI Data Format, pan bulk dump)
    PanMemory p;
    p.source = std::min<int>(b[0], 2); p.depth = b[1]; p.hold = b[2];
    for (int i = 0; i < 4; ++i) p.R[i] = b[3 + i];
    for (int i = 0; i < 2; ++i) p.RR[i] = b[7 + i];
    for (int i = 0; i < 5; ++i) p.L[i] = int(b[9 + i]) - 32;        // offset binary
    for (int i = 0; i < 2; ++i) p.RL[i] = int(b[14 + i]) - 32;
    p.loop = std::min<int>(b[16], 3);
    p.name = text(b + 17, 10);
    p.fromDisk = true;
    return p;
}
void parseMultis(const std::vector<uint8_t>& d, DiskImage& out) {
    constexpr size_t MULTI0 = 0x1000, MULTI_SZ = 170;
    out.multis.clear();
    for (int m = 0; m < 16; ++m) {
        const uint8_t* r = d.data() + MULTI0 + MULTI_SZ * m;
        Multi mu;
        mu.number = m + 1;
        mu.name = text(r, 20);
        for (int c = 0; c < 16; ++c) {
            const uint8_t* x = r + 58 + 7 * c;
            MultiPart& p = mu.parts[c];
            p.memory = x[1] & 3; p.voiceNumber = x[2] + 1; p.volume = x[3];
            p.tune = int(x[4]) - 64; p.noteShift = int(x[5]) - 64; p.panRaw = x[6];
            p.out1 = x[0] & 1; p.out2 = (x[0] >> 1) & 1;
        }
        mu.effects = decodeEffects(r + 20);
        out.multis.push_back(mu);
    }
}

// Event encoding : 8n/9n advance n ticks; An dd advance; Cn kk vv note (gate n);
// Dn gg kk vv note (gate n<<7|gg); FB cc vv control; FD vv aftertouch; FE ll mm bend; BF filler; Bn dd unknown.
void parseTrack(const uint8_t* b, size_t n, SongTrack& t) {
    uint32_t tick = 0;
    size_t i = 0;
    while (i < n) {
        const int s = b[i];
        size_t j = i + 1;
        while (j < n && b[j] < 0x80) ++j;
        const uint8_t* x = b + i + 1;
        const size_t nx = j - i - 1;
        const int h = s >> 4;
        SongEvent e; e.tick = tick;
        if (h == 8 || h == 9) tick += uint32_t(s & 0x1F);
        else if (h == 0xA && nx == 1) tick += uint32_t(((s & 15) << 7) | x[0]);
        // a long rest: 2048 ticks more than an 0xA rest can say (0xBF 0x7F, the longest, comes in runs), measured in 0.27.3
        // against the synth's own playback: COREA 1's tracks then all end on the same tick
        else if (h == 0xB && nx == 1) tick += 2048u + uint32_t(((s & 15) << 7) | x[0]);
        // gates are kept in units of 4 ticks (a stored 3 plays 12 ticks on the synth)
        else if (h == 0xC && nx == 2) { e.kind = SongEvent::Note; e.a = x[0]; e.b = x[1]; e.gate = uint16_t(4 * (s & 15)); t.events.push_back(e); ++t.notes; }
        else if (h == 0xD && nx == 3) { e.kind = SongEvent::Note; e.a = x[1]; e.b = x[2]; e.gate = uint16_t(4 * (((s & 15) << 7) | x[0])); t.events.push_back(e); ++t.notes; }
        else if (s == 0xFB && nx == 2) { e.kind = SongEvent::Control; e.a = x[0]; e.b = x[1]; t.events.push_back(e); }
        else if (s == 0xFD && nx == 1) { e.kind = SongEvent::Aftertouch; e.a = x[0]; t.events.push_back(e); }
        else if (s == 0xFE && nx == 2) { e.kind = SongEvent::Bend; e.a = x[0]; e.b = x[1]; t.events.push_back(e); }
        else { ++t.unknownEvents; }
        i = j;
    }
    t.lengthTicks = tick;
}

void parsePatterns(const std::vector<uint8_t>& d, Song& song);
void parseSong(const std::vector<uint8_t>& d, DiskImage& out) {
    constexpr size_t HDR = 0x10800, SONG0 = 0x11400;
    out.song = Song{};
    if (d.size() <= SONG0) return;
    out.song.tempoGuess = d[HDR + 0x1C] ? d[HDR + 0x1C] : 120;
    // each track's output channel (0x2C, 16 bytes; the synth sends a track's notes there)
    for (int k = 0; k < 16; ++k) out.song.channels[size_t(k)] = d[HDR + 0x2C + size_t(k)] < 16 ? d[HDR + 0x2C + size_t(k)] : k;
    bool seen[16] = {};
    for (size_t a = SONG0; a + 1 < d.size(); ++a) {
        if (d[a] != 0xF0 || d[a + 1] > 0x0F) continue;
        size_t e = a + 2;
        while (e < d.size() && d[e] != 0xF2) ++e;
        if (e >= d.size()) break;
        const int n = d[a + 1];
        if (n != 15 && !seen[n]) {                 // track 16 is the pattern track: not played
            SongTrack t; t.number = n;
            parseTrack(d.data() + a + 2, e - a - 2, t);
            if (t.notes > 0 || !t.events.empty()) { out.song.lengthTicks = std::max(out.song.lengthTicks, t.lengthTicks); out.song.tracks.push_back(std::move(t)); }
            seen[n] = true;
        }
        a = a + 1;                                 // continue scanning after this match (as the reference does)
    }
    std::sort(out.song.tracks.begin(), out.song.tracks.end(), [](const SongTrack& x, const SongTrack& y) { return x.number < y.number; });
    parsePatterns(d, out.song);
}

// The patterns: every block tagged 15 after the song area's start, in the order stored. Each takes (body + 3) bytes of
// the pattern area (F0 0F, the events, F2). The table at 0x10C28 has 9 bytes per pattern number 1-99: bars, the block's
// first and last byte in the pattern area (3 bytes each: x*512 + y*256 + z), then two bytes whose meaning isn't known.
// The 3 bytes at 0x10C23 give the pattern area's size. A table entry counts only when it points exactly at a block.

void parsePatterns(const std::vector<uint8_t>& d, Song& song) {
    constexpr size_t SONG0 = 0x11400, TABLE = 0x10C26, AREA = 0x10C23, METERS = 0x1083C, TRACKFLAGS = 0x1082A,
                     PATTERN_TRACK = TABLE + 99 * 9;
    if (d.size() > METERS + 999) song.meters.assign(d.begin() + long(METERS), d.begin() + long(METERS + 999));
    // track 16: only when the header's track flags (bit 15) say it has data; must end with 0xFF and nest properly
    if (d.size() > PATTERN_TRACK + 256 && (d[TRACKFLAGS + 1] & 0x80)) {
        std::vector<uint8_t> t;
        int depth = 0;
        bool ok = false;
        for (size_t a = PATTERN_TRACK; a < PATTERN_TRACK + 256; ++a) {
            const uint8_t b = d[a];
            if (b == 0xFF) { ok = true; break; }
            if (b >= 1 && b <= 99) t.push_back(b);
            else if (b == 0x80) { ++depth; t.push_back(b); }
            else if (b >= 0x81 && b <= 0x80 + 99) { --depth; t.push_back(b); }
            else break;
            if (depth < -1) break;
        }
        if (ok && !t.empty()) song.patternTrack = std::move(t);
    }
    struct Block { size_t at, len; uint32_t offset; };
    std::vector<Block> blocks;
    uint32_t offset = 0;
    for (size_t a = SONG0; a + 1 < d.size(); ++a) {
        if (d[a] != 0xF0 || d[a + 1] > 0x0F) continue;
        size_t e = a + 2;
        while (e < d.size() && d[e] != 0xF2) ++e;
        if (e >= d.size()) break;
        if (d[a + 1] == 15) { blocks.push_back({a + 2, e - a - 2, offset}); offset += uint32_t(e - a - 2 + 3); }
        a = e;
    }
    if (blocks.empty() || d.size() < TABLE + 99 * 9) return;
    auto v3 = [&](size_t p) { return uint32_t(d[p]) * 512 + uint32_t(d[p + 1]) * 256 + d[p + 2]; };
    std::vector<int> numberOf(blocks.size(), 0), barsOf(blocks.size(), 0), meterOf(blocks.size(), 0x1C);
    int matched = 0;
    if (v3(AREA) == offset)                        // the area size agrees: read the table
        for (int i = 0; i < 99; ++i) {
            const size_t r = TABLE + 9 * size_t(i);
            if (d[r] != 1) continue;               // not in use
            const uint32_t st = v3(r + 3), en = v3(r + 6);
            for (size_t k = 0; k < blocks.size(); ++k)
                if (blocks[k].offset == st && en == st + blocks[k].len + 2 && numberOf[k] == 0) {
                    numberOf[k] = i + 1; meterOf[k] = d[r + 1]; barsOf[k] = d[r + 2]; ++matched; break;
                }
        }
    song.patternsByTable = matched == int(blocks.size());
    for (size_t k = 0; k < blocks.size(); ++k) {
        SongPattern p;
        p.number = song.patternsByTable ? numberOf[k] : int(k) + 1;
        parseTrack(d.data() + blocks[k].at, blocks[k].len, p.track);
        p.track.number = 15;
        if (song.patternsByTable && !decodeMeter(uint8_t(meterOf[k]), p.beatsPerBar, p.beatUnit)) { p.beatsPerBar = 4; p.beatUnit = 4; }
        const int bar = Song::ppq * 4 * p.beatsPerBar / p.beatUnit;
        const int fromTicks = int((p.track.lengthTicks + uint32_t(bar) - 1) / uint32_t(bar));
        p.bars = std::clamp(song.patternsByTable && barsOf[k] >= 1 ? barsOf[k] : fromTicks, 1, 32);
        if (p.number >= 1 && p.number <= 99) song.patterns.push_back(std::move(p));
    }
    std::sort(song.patterns.begin(), song.patterns.end(), [](const SongPattern& x, const SongPattern& y) { return x.number < y.number; });
}
size_t voiceOffset(int k) { return k < 48 ? VOICE_A + SIZE_A * size_t(k) : VOICE_B + SIZE_B * size_t(k - 48); }
size_t voiceSize(int k) { return k < 48 ? SIZE_A : SIZE_B; }

Voice decodeVoice(const uint8_t* r, int k, size_t size, const DiskImage* disk) {
    Voice v;
    v.slot = k + 1;
    v.mode = r[0];
    v.modeName = modeName(v.mode);
    v.name = text(r + 1, 10);
    const char* layout = modeLayout(v.mode);
    if (!layout && v.mode != 10) { return v; }
    v.decoded = true;
    v.volume = r[63];
    {
        VoiceControllers& c = v.controllers;
        c.bendRange = r[40]; c.aftertouchBend = sm(r[41], 4);
        c.pitchModAssign = r[42]; c.pitchModDepth = r[43];
        c.ampModAssign = r[44]; c.ampModDepth = r[45];
        c.filterModAssign = r[46]; c.filterModDepth = r[47];
        c.panLfoAssign = r[48]; c.panLfoDepth = r[49];
        c.cutoffAssign = r[50]; c.cutoffDepth = r[51];
        c.panBiasAssign = r[52]; c.panBiasDepth = r[53];
        c.egBiasAssign = r[54]; c.egBiasDepth = r[55];
        c.volumeAssign = r[56]; c.volumeLowLimit = r[57];
        c.microTuning = r[58]; c.randomPitch = r[59];
        microTuning(c.microTuning, disk, v.micro);
        c.portamentoMode = r[60]; c.portamentoTime = r[61];
    }
    v.effects = decodeEffects(r + 11);
    if (v.mode == 10) {
        // drum set: 61 keys x 7 bytes from byte 66: [alternate/output][source][wave][level][fine][shift][pan]
        v.isDrumSet = true;
        for (int i = 0; i < 61 && size_t(66 + 7 * i + 7) <= size; ++i) {
            const uint8_t* x = r + 66 + 7 * i;
            DrumKey dk;
            dk.alternate = (x[0] & 0x40) != 0; dk.out1 = x[0] & 1; dk.out2 = (x[0] >> 1) & 1;
            dk.source = x[1]; dk.wave = x[2]; dk.level = x[3];
            dk.fine = int(x[4]) - 64; dk.noteShift = int(x[5]) - 64; dk.pan = int(x[6]) - 31;
            v.drumKeys.push_back(dk);
        }
        return v;
    }
    size_t p = size > SIZE_A ? 102 : 84;       // bank D layout: four switch blocks before the elements
    for (int i = 0; layout[i]; ++i) {
        Element e;
        e.sw = decodeSwitches(r + 66 + 9 * i);
        e.pan = disk ? disk->panMemory(e.sw.panTable) : presetPan(0);
        if (layout[i] == 'F') {
            if (p + FM_SZ > size) break;
            e.type = Element::Type::FM; e.fm = decodeFm(r + p); e.blockOffset = int(p); e.switchOffset = 66 + 9 * i; p += FM_SZ;
        } else {
            if (p + WM_SZ > size) break;
            e.type = Element::Type::WM; e.wm = decodeWm(r + p); e.blockOffset = int(p); e.switchOffset = 66 + 9 * i; p += WM_SZ;
        }
        v.elements.push_back(e);
    }
    return v;
}
} // namespace
PanMemory decodePanRecord(const uint8_t* b) { return decodePan(b); }   // for PresetData.cpp

void decodeMicroTable(const int raw[128], float pitch[128]) {
    // 1/1024 octave above C#-2 (MIDI 1); the synth keeps pitches below that as their place within the octave only
    int v[128];
    for (int n = 0; n < 128; ++n) v[n] = raw[n];
    auto fix = [&](int n, int neighbour) {
        if (v[n] < 1024 && std::abs(v[n] - 1024 - v[neighbour]) < std::abs(v[n] - v[neighbour])) v[n] -= 1024;
    };
    for (int n = 63; n >= 0; --n) fix(n, n + 1);
    for (int n = 65; n < 128; ++n) fix(n, n - 1);
    for (int n = 0; n < 128; ++n) pitch[n] = 1.f + float(v[n]) * 12.f / 1024.f;
}

bool decodeMeter(uint8_t v, int& beats, int& unit) {
    const int b = (v >> 3) + 1, sixteenths = v & 7;
    if (v > 0x7F || (sixteenths != 4 && sixteenths != 2 && sixteenths != 1)) return false;
    beats = b; unit = 16 / sixteenths;
    return true;
}

EffectSettings decodeEffects(const uint8_t* b) {
    EffectSettings e;
    e.mode = std::min<int>(b[0], 3);
    for (int u = 0; u < 2; ++u) {
        const uint8_t* m = b + 1 + 7 * u;
        e.mod[u].type = m[0]; e.mod[u].balance = m[1]; e.mod[u].level = m[2];
        for (int i = 0; i < 4; ++i) e.mod[u].p[i] = m[3 + i];
        const uint8_t* r = b + 15 + 6 * u;
        e.rev[u].type = r[0]; e.rev[u].balance = r[1]; e.rev[u].level = r[2];
        for (int i = 0; i < 3; ++i) e.rev[u].p[i] = r[3 + i];
    }
    e.mix1 = b[27] & 1; e.mix2 = b[28] & 1;
    return e;
}

void DiskImage::reparseMultis() { parseMultis(raw, *this); }

PanMemory DiskImage::panMemory(int b) const {
    if (b >= 0 && b < 32) return pans[b];
    return presetPan(std::clamp(b - 32, 0, 63));
}

bool Voice::hasFM() const {
    for (auto& e : elements) if (e.type == Element::Type::FM) return true;
    return false;
}
bool Voice::hasSamples() const {
    if (isDrumSet) return true;
    for (auto& e : elements) if (e.type == Element::Type::WM) return true;
    return false;
}

bool DiskImage::parse(const std::vector<uint8_t>& d, DiskImage& out, std::string& err) {
    const size_t need = VOICE_B + SIZE_B * 16;
    if (d.size() < 7 || std::string(d.begin(), d.begin() + 3) != "SY1") {
        err = "This doesn't look like a disk file Evenkeel can read (missing the \"SY1\" header)."; return false;
    }
    const std::string kind = d.size() >= 10 ? std::string(d.begin() + 4, d.begin() + 10) : std::string();
    if (kind == "SEQALL") { err = "This is a \"Seq All\" file: songs and patterns only, without voices. Evenkeel opens \"All\" (.T) and \"Synth All\" (.J) files."; return false; }
    if (d.size() < need) { err = "File is too small to be an All or Synth All disk image."; return false; }
    out.synthAll = kind == "SYNALL";
    out.title = text(d.data() + 0x20, 40);
    out.raw = d;
    out.original = d;
    out.fileSize = d.size();
    out.wideAt.fill(0);
    out.matrices.fill(ModMatrix{});
    out.originalMatrices.fill(ModMatrix{});
    out.voices.clear();
    for (int i = 0; i < 32; ++i) out.pans[i] = decodePan(d.data() + 0x800 + 27 * size_t(i));
    for (int t = 0; t < 2; ++t) {
        const uint8_t* m = d.data() + (t == 0 ? 0x200 : 0x310);
        // each note: a 16-bit pitch in 1/1024 octave steps (1.17 cents, the SY77's fine-tuning step) above C#-2 (MIDI 1)
        int raw[128];
        for (int n = 0; n < 128; ++n) raw[n] = m[2 * n] * 256 + m[2 * n + 1];
        decodeMicroTable(raw, out.microTables[t]);
        out.microNames[t] = text(m + 256, 10);
        bool blank = true;                                     // an unused table (all zero): equal temperament
        for (int n = 0; n < 256; ++n) blank &= m[n] == 0;
        if (blank) for (int n = 0; n < 128; ++n) out.microTables[t][n] = float(n);
    }
    for (int k = 0; k < 64; ++k) {
        const size_t off = k < 48 ? VOICE_A + SIZE_A * k : VOICE_B + SIZE_B * (k - 48);
        const size_t size = k < 48 ? SIZE_A : SIZE_B;
        out.voices.push_back(decodeVoice(d.data() + off, k, size, &out));
    }
    parseMultis(d, out);
    parseSong(d, out);
    return true;
}

bool DiskImage::load(const std::string& path, DiskImage& out, std::string& err) {
    std::ifstream f(u8path(path), std::ios::binary);
    if (!f) { err = "Couldn't open the file."; return false; }
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    out.path = path;
    if (!parse(data, out, err)) return false;
    // the mod matrices saved beside the disk, if any
    std::ifstream side(u8path(matrixSidecarPath(path)));
    for (std::string line; std::getline(side, line);) {
        if (line.empty() || line[0] == '#') continue;
        const size_t sp = line.find(' ');
        if (sp == std::string::npos) continue;
        const int k = std::atoi(line.substr(0, sp).c_str()) - 1;
        ModMatrix m;
        if (k < 0 || k >= int(out.voices.size()) || !matrixFromText(line.substr(sp + 1), m)) continue;
        out.matrices[size_t(k)] = out.originalMatrices[size_t(k)] = m;
        out.voices[size_t(k)].matrix = m;
    }
    return true;
}

const char* presetWaveName(int w) {
    static const char* names[] = {nullptr,
        "Piano","Trumpet","MuteTp","Horn","Flugel","Trombone","Brass","Flute","Clarinet","Tenor Sax","Alto Sax","GtrSteet",
        "EGSngl","EGHumbk","EG Harmo","EG mute","E.Bass","Thumping","Popping","Freltess","Wood Bass","Shamisen","Koto",
        "Violin","Pizz","Strings","AntgBass","Anlg Brs","Chorus","Texture 1","Vib 1","Marimba","Tubular","CeleWv","HarpsiWv",
        "E.P. Wv","PipeWv","Organ Wv","TubaWv","PiccoWv","S.SaxWv","BassonWv","RecoWv","MuteTpWv","GutWv","12StrWv",
        "Bass Wv","Cello Wv","ContraWv","Xylo Wv","GlockWv","Harp Wv","SitarWv","StIDrmWv","MtReedWv","Vox Attack",
        "AnlgSaw 1","AnlgSaw 2","Digital 1","Digital 2","Digital 3","Pulse 10","Pulse 25","Pulse 50","Tri","Piano Np",
        "E.P. Np","Vibe Np","DmpPiano","Bottle 1","Bottle 2","Bottle 3","Tube","Vocal Ga","Vocal Ba","Sax trans",
        "Bow trans","Texture 5","Texture 6","Bamboo","Cup Echo","Digi Atk","Texture 3","Texture 4","Water","Steam","Narrow","Airy",
        "Texture 2","Noise","Bell mix","Breath Vox","BD1","BD2","BD3","BD4","SD1","SD2","SD3","SD roll","Rim","Tom 1","Tom 2",
        "HH closed","HH open","Crash","Ride","Claps","Cowbell","Tambrn","Shaker","Analg Perc"};
    return (w >= 1 && w <= 112) ? names[w] : nullptr;
}

} // namespace evk

namespace evk {
size_t DiskImage::voiceOffset(int k) { return evk::voiceOffset(k); }
size_t DiskImage::voiceSize(int k) { return evk::voiceSize(k); }

void DiskImage::reparseVoice(int k) {
    if (k < 0 || k >= int(voices.size())) return;
    voices[size_t(k)] = decodeVoice(raw.data() + recordOffset(k), k, recordSize(k), this);   // same object: pointers stay valid
    voices[size_t(k)].matrix = matrices[size_t(k)];
}

void DiskImage::widenVoice(int k) {
    if (k < 0 || k >= 48 || wideAt[size_t(k)]) return;
    const size_t at = raw.size();
    raw.resize(at + SIZE_B, 0);
    original.resize(at + SIZE_B, 0);
    std::string why;
    copyVoiceRecord(raw.data() + voiceOffset(k), k, raw.data() + at, 48, why);
    copyVoiceRecord(original.data() + voiceOffset(k), k, original.data() + at, 48, why);
    wideAt[size_t(k)] = at;
    reparseVoice(k);
}

void DiskImage::dropWide() {
    wideAt.fill(0);
    if (fileSize) { raw.resize(fileSize); original.resize(fileSize); }
    for (int k = 0; k < int(voices.size()); ++k) reparseVoice(k);
}

std::vector<uint8_t> DiskImage::hwRecord(int k) const {
    const size_t o = voiceOffset(k), n = voiceSize(k);
    if (!isWide(k)) return std::vector<uint8_t>(raw.begin() + long(o), raw.begin() + long(o + n));
    // cut to what the slot holds: one element of each kind fewer (4FM -> 2FM, 4WM -> 2WM, 2FM+2WM -> 1FM+1WM)
    std::vector<uint8_t> wide(raw.begin() + long(recordOffset(k)), raw.begin() + long(recordOffset(k) + recordSize(k)));
    const int mode = wide[0];
    const int fit = mode == 2 ? 1 : mode == 7 ? 6 : mode == 9 ? 8 : mode;
    std::string why;
    if (fit != mode) changeVoiceMode(wide.data(), wide.size(), 48, fit, why);
    std::vector<uint8_t> out(n, 0);
    copyVoiceRecord(wide.data(), 48, out.data(), k, why);
    return out;
}

bool DiskImage::voiceEdited(int k) const {
    if (k < 0 || k >= int(voices.size())) return false;
    const size_t o = recordOffset(k), n = recordSize(k);
    return !std::equal(raw.begin() + long(o), raw.begin() + long(o + n), original.begin() + long(o)) || !(matrices[size_t(k)] == originalMatrices[size_t(k)]);
}

bool DiskImage::anyEdited() const { return raw != original || matrices != originalMatrices; }

void DiskImage::revertVoice(int k) {
    if (k < 0 || k >= int(voices.size())) return;
    const size_t o = recordOffset(k), n = recordSize(k);
    std::copy(original.begin() + long(o), original.begin() + long(o + n), raw.begin() + long(o));
    matrices[size_t(k)] = originalMatrices[size_t(k)];
    reparseVoice(k);
}

bool DiskImage::save(const std::string& toPath, std::string& err) {
    std::ofstream f(u8path(toPath), std::ios::binary | std::ios::trunc);
    if (!f) { err = "Couldn't write to that location."; return false; }
    // the file's own bytes, with each wide voice written into its slot as the SY77 can hold it
    std::vector<uint8_t> out(raw.begin(), raw.begin() + long(fileSize ? std::min(fileSize, raw.size()) : raw.size()));
    for (int k = 0; k < 48; ++k)
        if (isWide(k)) { const auto r = hwRecord(k); std::copy(r.begin(), r.end(), out.begin() + long(voiceOffset(k))); }
    f.write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size()));
    if (!f) { err = "Writing the file failed."; return false; }
    f.close();
    // the mod matrices beside it (none: no sidecar, and an old one goes)
    const std::string side = matrixSidecarPath(toPath);
    bool anyMatrix = false;
    for (const auto& m : matrices) anyMatrix = anyMatrix || !m.isDefault();
    if (anyMatrix) {
        std::ofstream sf(u8path(side), std::ios::trunc);
        sf << "# Evenkeel mod matrix for " << toPath.substr(toPath.find_last_of("/\\") + 1) << ": voice, then source,destination,amount,element,operator per route\n";
        for (int k = 0; k < int(voices.size()) && k < 64; ++k)
            if (!matrices[size_t(k)].isDefault()) sf << (k + 1) << ' ' << matrixToText(matrices[size_t(k)]) << '\n';
        if (!sf) { err = "The disk was saved, but its mod matrix file couldn't be written."; original = raw; path = toPath; return false; }
    } else {
        std::remove(side.c_str());
    }
    originalMatrices = matrices;
    original = raw;            // the saved state is the new baseline
    path = toPath;
    return true;
}
// ---------------------------------------------------------------- micro tuning
namespace {
const char* kKeys[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
// cents away from equal temperament for each pitch class, with the tuning's key on C
const double kJust[12] = {0, 11.73, 3.91, 15.64, -13.69, -1.96, -9.78, 1.96, 13.69, -15.64, 17.60, -11.73};
const double kMeanTone[12] = {0, -23.95, -6.84, 10.26, -13.69, 3.42, -20.53, -3.42, -27.37, -10.26, 6.84, -17.11};
const double kPythagorean[12] = {0, 13.69, 3.91, -5.87, 7.82, -1.96, 11.73, 1.96, 15.64, 5.87, -3.91, 9.78};
const double kWerckmeister[12] = {0, -9.78, -7.82, -5.87, -9.78, -1.96, -11.73, -3.91, -7.82, -11.73, -3.91, -7.82};
const double kKirnberger[12] = {0, -9.78, -6.84, -5.87, -13.69, -1.96, -9.78, -3.42, -7.82, -10.26, -3.91, -11.73};
const double kVallotti[12] = {5.87, 0, 1.96, 3.91, -1.96, 7.82, -1.96, 3.91, 1.96, 0, 5.87, -3.91};   // GUESS: one common form
std::string presetName(int p) {     // 1-64
    if (p == 1) return "Equal temperament";
    if (p <= 13) return std::string("Pure major ") + kKeys[p - 2];
    if (p <= 25) return std::string("Pure minor ") + kKeys[(p - 14 + 9) % 12];
    if (p <= 37) return std::string("Mean tone ") + kKeys[p - 26];
    if (p <= 49) return std::string("Pythagorean ") + kKeys[p - 38];
    static const char* rest[15] = {"Werckmeister", "Kirnberger", "Vallotti & Young", "1/4 shifted equal", "1/4 tone", "1/8 tone",
                                   "Extra 1", "Extra 2", "Extra 3", "1/4 Tone lo", "Harmonic A", "Reverse", "Extra 4", "Extra 5", "Extra 6"};
    return p <= 64 ? rest[p - 50] : "?";
}
void rotated(const double* table, int root, float pitch[128]) {
    for (int n = 0; n < 128; ++n) pitch[n] = float(n + table[((n - root) % 12 + 12) % 12] / 100.0);
}
} // namespace

std::string microTuningName(int sel, const DiskImage* d) {
    if (sel == 0 || sel == 1) return "I" + std::to_string(sel + 1) + (d && !d->microNames[sel].empty() ? " " + d->microNames[sel] : std::string());
    if (sel >= 2 && sel <= 65) return "P" + std::to_string(sel - 1) + " " + presetName(sel - 1);
    if (sel == 66 || sel == 67) return "C" + std::to_string(sel - 65) + " (card)";
    return "?";
}

bool microTuningKnown(int sel) {
    const int p = sel - 1;
    if (sel >= 2 && sel <= 65 && presetTuningReal(p)) return true;
    return sel == 0 || sel == 1 || (sel >= 2 && sel <= 65 && !(p == 56 || p == 57 || p == 58 || p == 62 || p == 63 || p == 64));
}

void microTuning(int sel, const DiskImage* d, float pitch[128]) {
    for (int n = 0; n < 128; ++n) pitch[n] = float(n);
    if ((sel == 0 || sel == 1) && d) { for (int n = 0; n < 128; ++n) pitch[n] = d->microTables[sel][n]; return; }
    if (sel < 2 || sel > 65) return;
    const int p = sel - 1;
    if (realPresetTuning(p, pitch)) return;                            // the synth's own, from a dump
    if (p == 1) return;
    if (p <= 13) { rotated(kJust, p - 2, pitch); return; }
    if (p <= 25) { const int root = (p - 14 + 9) % 12; rotated(kJust, (root + 3) % 12, pitch); return; }   // minor: the relative major's pure scale
    if (p <= 37) { rotated(kMeanTone, p - 26, pitch); return; }
    if (p <= 49) { rotated(kPythagorean, p - 38, pitch); return; }
    switch (p) {
        case 50: rotated(kWerckmeister, 0, pitch); return;
        case 51: rotated(kKirnberger, 0, pitch); return;
        case 52: rotated(kVallotti, 0, pitch); return;
        case 53: for (int n = 0; n < 128; ++n) pitch[n] = float(n) + 0.5f; return;            // equal, 50 cents up
        case 54: for (int n = 0; n < 128; ++n) pitch[n] = 60.f + (n - 60) * 0.5f; return;     // 24 steps per octave
        case 55: for (int n = 0; n < 128; ++n) pitch[n] = 60.f + (n - 60) * 0.25f; return;    // 48 steps per octave
        case 59: for (int n = 0; n < 128; ++n) pitch[n] = 48.f + (n - 60) * 0.5f; return;     // GUESS: an octave lower
        case 60: {                                                     // white keys: harmonics of A; black keys: of E
            int white = 0, black = 0;                                  // GUESS: both series start at the bottom of the keyboard
            static const bool isBlack[12] = {0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0};
            for (int n = 0; n < 128; ++n) {
                const double f = isBlack[n % 12] ? 41.2034 * (++black) : 27.5 * (++white);   // E0, A-1 (Hz)
                pitch[n] = float(69.0 + 12.0 * std::log2(f / 440.0));
            }
            return;
        }
        case 61: for (int n = 0; n < 128; ++n) pitch[n] = float(120 - n); return;              // mirrored around C3
        default: return;                                               // Extra 1-6 (the synth's six named preset tunings, not documented): GUESS equal
    }
}

} // namespace evk

namespace evk {
const char* modSourceName(int s) {
    static const char* n[] = {"None", "Main LFO", "Sub LFO", "Pitch envelope", "Filter 1 envelope", "Velocity", "Key (note number)",
                              "Mod wheel 1", "Mod wheel 2", "Aftertouch", "Breath (CC 2)", "Foot controller (CC 4)", "Expression (CC 11)",
                              "Pitch bend", "Random per note", "Macro 1", "Macro 2", "Macro 3", "Macro 4", "XY pad X", "XY pad Y",
                              "Tempo LFO 1", "Tempo LFO 2", "Step lane A", "Step lane B",
                              "Piece 1", "Piece 2", "Piece 3", "Piece 4", "Piece 5", "Piece 6", "Piece 7", "Piece 8",
                              "Piece 9", "Piece 10", "Piece 11", "Piece 12", "Piece 13", "Piece 14", "Piece 15", "Piece 16"};
    static_assert(sizeof(n) / sizeof(n[0]) == ModSlot::NumSources, "a name per source");
    return s >= 0 && s < ModSlot::NumSources ? n[s] : "?";
}
const char* modDestName(int d) {
    static const char* n[] = {"Off", "Pitch", "Operator level", "Filter cutoff", "Filter resonance", "Element level", "Pan",
                              "LFO speed", "Vibrato depth", "Tremolo depth", "Feedback", "FX 1 send", "FX 2 send", "FX 3 send", "FX 4 send", "FX 5 send", "FX 6 send"};
    return d >= 0 && d < ModSlot::NumDests ? n[d] : "?";
}
std::string modDestRange(int d) {
    static const char* n[] = {"", "12 semitones", "24 dB", "64 cutoff steps", "the whole resonance range", "24 dB", "full left / right",
                              "4 times faster or slower", "a full vibrato (pitch depth 127)", "a full tremolo (amp depth 127)", "the feedback doubled or off",
                              "the note sent fully into FX 1 (added to its part's send)", "the note sent fully into FX 2 (added to its part's send)",
                              "the note sent fully into FX 3 (added to its part's send)", "the note sent fully into FX 4 (added to its part's send)",
                              "the note sent fully into FX 5 (added to its part's send)", "the note sent fully into FX 6 (added to its part's send)"};
    return d >= 0 && d < ModSlot::NumDests ? n[d] : "";
}
double syncDivisionBeats(int d) {
    static const double b[kSyncDivisions] = {16, 8, 4, 2, 1.5, 1, 2.0 / 3, 0.75, 0.5, 1.0 / 3, 0.375, 0.25, 1.0 / 6, 0.125};
    return b[std::clamp(d, 0, kSyncDivisions - 1)];
}
const char* syncDivisionName(int d) {
    static const char* n[kSyncDivisions] = {"4 bars", "2 bars", "1 bar", "1/2", "1/4 dotted", "1/4", "1/4 triplet", "1/8 dotted", "1/8",
                                            "1/8 triplet", "1/16 dotted", "1/16", "1/16 triplet", "1/32"};
    return n[std::clamp(d, 0, kSyncDivisions - 1)];
}
const char* syncLfoShapeName(int s) {
    static const char* n[] = {"Sine", "Triangle", "Saw up", "Saw down", "Square", "Sample and hold"};
    return s >= 0 && s < SyncLfo::NumShapes ? n[s] : "?";
}
const char* modCurveName(int c) {
    static const char* n[] = {"Linear", "Exponential (slow start)", "Logarithmic (fast start)", "S-curve", "Stepped (8 steps)"};
    return c >= 0 && c < ModSlot::NumCurves ? n[c] : "?";
}
std::string matrixToText(const ModMatrix& m) {
    std::string t;
    int last = -1;
    for (int i = 0; i < ModMatrix::kSlots; ++i) if (!(m.slot[size_t(i)] == ModSlot{})) last = i;
    for (int i = 0; i <= last; ++i) {
        const ModSlot& s = m.slot[size_t(i)];
        if (i) t += ';';
        t += std::to_string(s.source) + ',' + std::to_string(s.dest) + ',' + std::to_string(s.amount) + ',' + std::to_string(s.element) + ',' + std::to_string(s.op);
        if (s.curve != 0 || s.smooth != 0) t += ',' + std::to_string(s.curve) + ',' + std::to_string(s.smooth);
    }
    for (int i = 0; i < 2; ++i)
        if (!(m.lfo[size_t(i)] == SyncLfo{})) {
            const auto& l = m.lfo[size_t(i)];
            t += "|L" + std::to_string(i + 1) + '=' + std::to_string(l.division) + ',' + std::to_string(l.shape) + ',' + (l.retrigger ? "1" : "0");
        }
    for (int i = 0; i < 2; ++i)
        if (!(m.lane[size_t(i)] == StepLane{})) {
            const auto& l = m.lane[size_t(i)];
            t += std::string("|") + char('A' + i) + '=' + std::to_string(l.length) + ',' + std::to_string(l.division) + ',' + (l.glide ? "1" : "0");
            for (int v : l.step) t += ',' + std::to_string(v);
        }
    t += modelsToText(m.models);
    return t;
}
bool matrixFromText(const std::string& all, ModMatrix& m) {
    m = ModMatrix{};
    const std::string text = all.substr(0, all.find('|'));
    size_t at = 0;
    for (int i = 0; i < ModMatrix::kSlots && at <= text.size(); ++i) {
        const size_t end = std::min(text.find(';', at), text.size());
        const std::string part = text.substr(at, end - at);
        at = end + 1;
        if (part.empty()) { if (end >= text.size()) break; continue; }
        int v[7] = {0, 0, 0, 0, 0, 0, 0};
        const int got = std::sscanf(part.c_str(), "%d,%d,%d,%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]);
        if ((got != 5 && got != 7)
            || v[0] < 0 || v[0] >= ModSlot::NumSources || v[1] < 0 || v[1] >= ModSlot::NumDests
            || v[2] < -100 || v[2] > 100 || v[3] < 0 || v[3] > 4 || v[4] < 0 || v[4] > 6
            || v[5] < 0 || v[5] >= ModSlot::NumCurves || v[6] < 0 || v[6] > 2000) { m = ModMatrix{}; return false; }
        ModSlot& s = m.slot[size_t(i)];
        s.source = v[0]; s.dest = v[1]; s.amount = v[2]; s.element = v[3]; s.op = v[4]; s.curve = v[5]; s.smooth = v[6];
        if (end >= text.size()) break;
    }
    // the sections after the routes (LFO 3/4, step lanes); one that doesn't parse is left at its default
    for (size_t p = all.find('|'); p != std::string::npos; p = all.find('|', p + 1)) {
        const size_t e = std::min(all.find('|', p + 1), all.size());
        const std::string sec = all.substr(p + 1, e - p - 1);
        if (sec.size() > 3 && sec[0] == 'L' && (sec[1] == '1' || sec[1] == '2') && sec[2] == '=') {
            int d, sh, r;
            if (std::sscanf(sec.c_str() + 3, "%d,%d,%d", &d, &sh, &r) == 3 && d >= 0 && d < kSyncDivisions && sh >= 0 && sh < SyncLfo::NumShapes)
                m.lfo[size_t(sec[1] - '1')] = SyncLfo{d, sh, r != 0};
        } else if (sec.size() > 2 && (sec[0] == 'A' || sec[0] == 'B') && sec[1] == '=') {
            StepLane l;
            std::vector<int> v;
            for (size_t q = 2; q < sec.size();) {
                const size_t c = std::min(sec.find(',', q), sec.size());
                v.push_back(std::atoi(sec.substr(q, c - q).c_str()));
                q = c + 1;
            }
            if (v.size() == 3 + StepLane::kSteps && v[0] >= 1 && v[0] <= 16 && v[1] >= 0 && v[1] < kSyncDivisions) {
                l.length = v[0]; l.division = v[1]; l.glide = v[2] != 0;
                for (int k = 0; k < StepLane::kSteps; ++k) l.step[size_t(k)] = std::clamp(v[size_t(3 + k)], -100, 100);
                m.lane[size_t(sec[0] - 'A')] = l;
            }
        } else if (sec.size() > 4 && sec[0] == 'M') {
            modelsFromSection(sec, m.models);
        }
    }
    return true;
}
std::string matrixSidecarPath(const std::string& diskPath) { return diskPath + ".evkmod"; }
} // namespace evk
