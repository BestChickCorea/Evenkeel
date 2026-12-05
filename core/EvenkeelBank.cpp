// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel's own internal bank (see EvenkeelBank.h). Everything here is written field by field:
//  - the file layout and the neutral value of every field come from the SY77's format (its initialised voice);
//  - FM elements use real SY77 algorithms, with each operator's wiring bytes exactly as the SY77 writes them for that
//    algorithm, so the voices play the same on the hardware; only levels, frequencies and envelopes are chosen here;
//  - sample elements play the SY77's preset waves by number (in Evenkeel: its own wave ROM, or your samples).
#include "EvenkeelBank.h"
#include "VoiceFileDisk.h"
#include "WmWaves.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>

namespace evk::bank {
namespace {
using Bytes = std::vector<uint8_t>;

constexpr size_t kImage = 0x10400;                                  // a Synth All file
constexpr size_t VOICE_A = 0x2000, SIZE_A = 720, VOICE_B = 0xA800, SIZE_B = 1376, MULTI0 = 0x1000, MULTI_SZ = 170;
constexpr size_t FM_SZ = 313, WM_SZ = 99;

// ---------------------------------------------------------------- neutral values (the SY77's initialised voice)
const uint8_t kOp[39] = {63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 0, 0, 3, 63, 0, 0, 0, 0, 0,
                         0, 0x05, 0x3f, 0, 0, 0x0e, 0x80, 0, 0, 0x24, 0x37, 0x4c, 0x60, 0x80, 0x80, 0x80, 0x80, 0, 1, 0};
// (pitch EG range bytes: FM 3 = 1/2 octave, WM 2 = 1 octave, as the hardware reads them; measured in 0.27)
const uint8_t kFmCommon[26] = {0x1d, 63, 63, 63, 63, 64, 64, 64, 64, 64, 3, 0, 0, 0x41, 0, 0, 0, 0, 0, 0, 0, 0, 0x50, 0, 0, 0};
const uint8_t kFilter[25] = {0, 127, 1, 0, 0, 0, 0, 0, 0, 64, 64, 64, 64, 64, 64, 64, 0, 0x24, 0x37, 0x4c, 0x60, 0x80, 0x80, 0x80, 0x80};
const uint8_t kWm[99] = {0, 0x40, 0, 0x3c, 0x40, 3, 63, 63, 63, 63, 64, 64, 64, 64, 64, 2, 0, 0, 0x41, 0, 0, 0, 0, 0, 0, 0,
                          0, 127, 1, 0, 0, 0, 0, 0, 0, 64, 64, 64, 64, 64, 64, 64, 0, 0x24, 0x37, 0x4c, 0x60, 0x80, 0x80, 0x80, 0x80,
                          0, 127, 1, 0, 0, 0, 0, 0, 0, 64, 64, 64, 64, 64, 64, 64, 0, 0x24, 0x37, 0x4c, 0x60, 0x80, 0x80, 0x80, 0x80,
                          0, 0, 0, 0, 63, 63, 63, 0, 63, 63, 63, 0, 0x24, 0x37, 0x4c, 0x60, 0x80, 0x80, 0x80, 0x80, 0, 0, 0};
const uint8_t kSwitch[9] = {127, 0, 64, 0, 127, 1, 127, 32, 6};
// voice common bytes 40-65: controllers (bend 2, wheel 1 = vibrato ...), micro tuning P1 (equal), volume
const uint8_t kControllers[26] = {2, 0, 1, 64, 12, 64, 1, 0, 13, 64, 12, 0, 10, 0, 2, 0, 14, 0, 2, 0, 1, 0, 3, 127, 0, 0};

// The wiring bytes of the algorithms used, per operator OP6..OP1: input 1, input 2, destination register,
// accumulator flags (as the SY77 writes them; see analyseRouting for what they mean).
struct AlgWiring { int number; int w[6][5]; };
const AlgWiring kAlgs[] = {
    {42, {{6, 0, 1, 0, 1}, {1, 0, 0, 1, 0}, {7, 0, 2, 0, 1}, {1, 0, 0, 1, 1}, {8, 0, 3, 0, 1}, {1, 0, 0, 1, 1}}},   // 6>5 4>3 2>1, each modulator with feedback
    {34, {{0, 0, 1, 1, 0}, {1, 0, 2, 0, 1}, {1, 0, 0, 1, 0}, {0, 0, 3, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 1, 1}}},   // 6>5>4, 3>2>1
    {30, {{0, 0, 1, 1, 0}, {1, 0, 2, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 1, 0}, {0, 8, 3, 0, 1}, {1, 0, 0, 1, 1}}},   // 6>5>4>3, 2 (fb) >1
    {31, {{0, 0, 1, 1, 0}, {0, 0, 2, 0, 1}, {1, 9, 0, 0, 1}, {1, 0, 0, 1, 0}, {8, 0, 3, 0, 1}, {1, 0, 0, 1, 1}}},   // (6+5)>4>3, 2 (fb) >1
    {11, {{6, 0, 1, 1, 0}, {0, 0, 2, 1, 1}, {0, 0, 3, 0, 1}, {1, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {1, 9, 0, 1, 0}}},   // 4>3>2>1 with 6 (fb) and 5 also into 1
    {39, {{0, 0, 1, 1, 0}, {0, 0, 2, 0, 1}, {1, 0, 3, 0, 1}, {1, 9, 0, 1, 0}, {0, 0, 0, 1, 1}, {0, 0, 0, 1, 1}}},   // 5>4>3 with 6 into 3; 2 and 1 alone
    {45, {{0, 0, 1, 1, 0}, {0, 0, 2, 1, 1}, {2, 0, 3, 1, 1}, {2, 0, 0, 1, 1}, {2, 0, 0, 1, 1}, {2, 0, 0, 1, 1}}},   // six carriers
};
const AlgWiring& alg(int n) { for (auto& a : kAlgs) if (a.number == n) return a; return kAlgs[0]; }

uint8_t sm(int v, int bits) { const int m = std::min(std::abs(v), (1 << bits) - 1); return uint8_t(m | (v < 0 ? 1 << bits : 0)); }
uint8_t clamp7(int v) { return uint8_t(std::clamp(v, 0, 127)); }
uint8_t off64(int v) { return uint8_t(std::clamp(v + 64, 0, 127)); }

// ---------------------------------------------------------------- what a voice is made of
struct OpD {
    double ratio = 1.0;          // frequency ratio to the key (0.5, 1, 1.41, 2 ...)
    double hz = 0;               // > 0: a fixed frequency instead
    int level = 0;               // output level 0-127 (a carrier's loudness; a modulator's depth)
    int ar = 63, d1 = 63, d2 = 63, rr = 45;   // envelope rates: attack, first decay, second decay, release (0-63)
    int l1 = 63, l2 = 63, sus = 63;           // envelope levels: peak, after decay 1, sustain (0-63)
    int vel = 0;                 // velocity sensitivity -7..7
    int rs = 0;                  // rate scaling 0..7 (higher notes faster)
    int det = 0;                 // detune -15..15
    int wave = 0;                // 0 = sine ... 15
    int ams = 0;                 // LFO amplitude sensitivity 0-7
    int ks = 0;                  // keyboard level scaling: offset at the top of the keyboard (negative = quieter)
    int ksLow = 0;               // ... and at the bottom
};
struct FilterD { int mode = 0, cutoff = 127, res = 0; int env = 0, er = 50, decay = 20, sus = 0; int vel = 0; bool lfo = false; int keyTrack = 0; };
struct FmD {
    int algNumber = 42;
    OpD op[7];                   // op[1] .. op[6]
    int fb = 0;                  // feedback inputs' level (0-7)
    int in[7][2] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}};   // override an input's level
    int lfoSpeed = 0x41, lfoDelay = 0, pmd = 0, amd = 0, lfoWave = 0;
    int pegL0 = 0, pegR1 = 63;   // pitch envelope: start offset (-64..63) gliding to 0 at rate R1
    FilterD filter;
};
struct WmD {
    int wave = 1;                // preset wave number 1-112 (as the SY77 lists them)
    int ar = 63, d1 = 63, l2 = 63, d2 = 63, sus = 63, decay = 0, rr = 45;   // R1 attack, R2 -> L2, R3 -> L3 (sustain), R4 -> 0 (0 = hold), release
    int vel = 3, fine = 0, pms = 3;
    int lfoSpeed = 0x41, lfoDelay = 0, pmd = 0, amd = 0, ams = 0;
    int pegL0 = 0, pegR1 = 63;
    FilterD filter;
};
struct SwitchD { int level = 127, detune = 0, shift = 0, noteLo = 0, noteHi = 127, velLo = 1, velHi = 127, pan = 32; };
struct FxD {
    int mode = 1;                // 1: group 1 through Mod 1 and Rev 1; group 2 through Mod 2 and Rev 2
    int mod = 0, modBal = 50, modP[4] = {3, 40, 0, 0};
    int rev = 1, revBal = 25, revP[3] = {19, 9, 20};   // Rev.Hall 2.2 s, LPF 5.7 kHz, 20 ms
};
FxD hall (int bal = 25, int time = 19) { FxD f; f.revBal = bal; f.revP[0] = time; return f; }
FxD room (int bal = 20) { FxD f; f.rev = 2; f.revBal = bal; f.revP[0] = 9; return f; }
FxD plate (int bal = 25) { FxD f; f.rev = 3; f.revBal = bal; f.revP[0] = 15; return f; }
FxD chorusHall (int rbal = 25, int cbal = 50, int speed = 3, int depth = 40) { FxD f = hall (rbal); f.mod = 1; f.modBal = cbal; f.modP[0] = speed; f.modP[1] = depth; return f; }
FxD ensembleHall (int rbal = 30) { FxD f = hall (rbal, 23); f.mod = 3; f.modBal = 60; f.modP[0] = 2; f.modP[1] = 50; return f; }
FxD tremoloRoom (int speed = 22, int depth = 45) { FxD f = room (18); f.mod = 4; f.modBal = 100; f.modP[0] = speed; f.modP[1] = depth; f.modP[2] = 8; return f; }
FxD flangeHall() { FxD f = hall (25); f.mod = 2; f.modBal = 50; f.modP[0] = 2; f.modP[1] = 50; f.modP[2] = 10; f.modP[3] = 40; return f; }
FxD distRev() { FxD f; f.rev = 31; f.revBal = 100; f.revP[0] = 12; f.revP[1] = 45; f.revP[2] = 60; return f; }
FxD echoHall() { FxD f; f.rev = 22; f.revBal = 35; f.revP[0] = 19; f.revP[1] = 70; f.revP[2] = 35; return f; }

// ---------------------------------------------------------------- writing fields
void writeFx (uint8_t* b, const FxD& f)          // 29 bytes (voice common 11-39, multi 20-48)
{
    b[0] = uint8_t(f.mode);
    for (int u = 0; u < 2; ++u)
    {
        uint8_t* m = b + 1 + 7 * u;
        m[0] = uint8_t(f.mod); m[1] = uint8_t(f.modBal); m[2] = 100;
        for (int i = 0; i < 4; ++i) m[3 + i] = uint8_t(f.modP[i]);
        uint8_t* r = b + 15 + 6 * u;
        r[0] = uint8_t(f.rev); r[1] = uint8_t(f.revBal); r[2] = 100;
        for (int i = 0; i < 3; ++i) r[3 + i] = uint8_t(f.revP[i]);
    }
    b[27] = 1; b[28] = 1;
}

void writeFilter (uint8_t* b, const FilterD& f, int which)
{
    std::memcpy (b, kFilter, 25);
    if (f.mode == 0 || (which == 1 && f.mode == 2)) return;
    b[0] = uint8_t(f.mode); b[1] = clamp7 (f.cutoff); b[2] = f.lfo ? 1 : 0;   // EG control unless the LFO moves it
    if (f.env != 0)
    {
        // L0 starts at env, falls (R1 = attack-ish, R2 = decay) to the sustain offset; release back to 0
        b[3] = uint8_t(f.er); b[4] = uint8_t(f.decay); b[5] = 63; b[6] = 63;
        b[7] = 30; b[8] = 30;
        b[9] = off64 (f.env); b[10] = off64 (f.env); b[11] = off64 (f.sus); b[12] = off64 (f.sus); b[13] = off64 (f.sus);
        b[14] = off64 (0); b[15] = off64 (0);
    }
    if (f.keyTrack != 0)                              // cutoff follows the keyboard: offsets at the break points
    {
        const int k = f.keyTrack;
        b[21] = uint8_t(128 - k); b[22] = uint8_t(128 - k / 3); b[23] = uint8_t(128 + k / 3); b[24] = uint8_t(128 + k);
    }
}

void writeOp (uint8_t* b, const OpD& o)
{
    std::memcpy (b, kOp, 39);
    b[0] = uint8_t(o.ar); b[1] = uint8_t(o.d1); b[2] = uint8_t(o.d2); b[3] = 63;       // R4 reaches the sustain level at once
    b[4] = uint8_t(o.rr); b[5] = uint8_t(o.rr);
    b[6] = uint8_t(o.l1); b[7] = uint8_t(o.l2); b[8] = uint8_t(o.sus); b[9] = uint8_t(o.sus);
    b[10] = 0; b[11] = 0;
    b[15] = sm (o.rs, 3); b[16] = uint8_t(o.ams); b[17] = sm (o.vel, 3);
    b[23] = uint8_t(o.wave);
    b[26] = sm (o.det, 4);
    b[27] = clamp7 (o.level);
    if (o.ks != 0 || o.ksLow != 0)
    {
        b[32] = uint8_t(std::clamp (128 + o.ksLow, 0, 255)); b[33] = 128;
        b[34] = uint8_t(std::clamp (128 + o.ks / 2, 0, 255)); b[35] = uint8_t(std::clamp (128 + o.ks, 0, 255));
    }
    if (o.hz > 0)                                    // fixed: 1 / 10 / 100 / 1000 Hz times 10^(fine/100)
    {
        b[24] |= 1;
        int c = o.hz >= 1000 ? 4 : o.hz >= 100 ? 3 : o.hz >= 10 ? 2 : 1;
        const double base[5] = {0, 1, 10, 100, 1000};
        b[37] = uint8_t(c); b[38] = uint8_t(std::clamp ((int) std::lround (100.0 * std::log10 (o.hz / base[c])), 0, 99));
    }
    else
    {
        const int c = o.ratio < 1.0 ? 0 : (int) std::floor (o.ratio + 1e-9);
        const double base = c == 0 ? 0.5 : c;
        b[37] = uint8_t(c); b[38] = uint8_t(std::clamp ((int) std::lround ((o.ratio / base - 1.0) * 100.0), 0, 99));
    }
}

void writeFm (uint8_t* e, const FmD& f)
{
    const auto& a = alg (f.algNumber);
    // carriers (the accumulator at the end) get the output level correction for their count
    int carriers = 0;
    {
        bool acc[7] = {};
        for (int i = 0; i < 6; ++i)
        {
            const int k = 6 - i, o0 = a.w[i][3], o1 = a.w[i][4];
            if (o0 == 1 && o1 == 0) { std::fill (acc, acc + 7, false); acc[k] = true; }
            else if (o0 == 1 && o1 == 1) acc[k] = true;
            else if (o0 == 0 && o1 == 0) std::fill (acc, acc + 7, false);
        }
        for (int k = 1; k <= 6; ++k) carriers += acc[k];
        for (int i = 0; i < 6; ++i)
        {
            const int k = 6 - i;
            uint8_t* b = e + 39 * i;
            writeOp (b, f.op[k]);
            const int s0 = a.w[i][0], s1 = a.w[i][1];
            b[19] = uint8_t(s0 | (s1 << 4));
            b[20] = uint8_t(a.w[i][2] | (a.w[i][3] << 2) | (a.w[i][4] << 4));
            auto level = [&] (int code, int slot) {
                if (f.in[k][slot] >= 0) return f.in[k][slot];
                if (code == 0) return 0;
                if (code >= 6 && code <= 8) return f.fb;    // feedback
                if (code == 2 || code == 10) return 0;      // the WM element or noise as an input: off unless asked
                return 7;
            };
            b[21] = uint8_t(level (s0, 0) | (level (s1, 1) << 3));
            b[22] = acc[k] ? uint8_t(carriers <= 1 ? 0 : carriers == 2 ? 1 : carriers) : 0;
        }
    }
    uint8_t* c = e + 234;
    std::memcpy (c, kFmCommon, 26);
    c[0] = uint8_t(a.number - 1);
    c[1] = uint8_t(f.pegR1); c[5] = off64 (f.pegL0);
    c[13] = uint8_t(f.lfoSpeed); c[14] = uint8_t(f.lfoDelay); c[15] = uint8_t(f.pmd); c[16] = uint8_t(f.amd); c[17] = f.filter.lfo ? 40 : 0;
    c[18] = uint8_t(f.lfoWave);
    writeFilter (e + 260, f.filter, 0);
    writeFilter (e + 285, FilterD {}, 1);
    e[310] = clamp7 (f.filter.res); e[311] = sm (f.filter.vel, 3); e[312] = sm (f.filter.lfo ? 5 : 0, 3);
}

void writeWm (uint8_t* e, const WmD& w)
{
    std::memcpy (e, kWm, 99);
    e[0] = 0; e[1] = uint8_t(std::clamp (w.wave, 1, 112) - 1);
    e[4] = off64 (w.fine); e[5] = uint8_t(w.pms);
    e[6] = uint8_t(w.pegR1); e[10] = off64 (w.pegL0);
    e[18] = uint8_t(w.lfoSpeed); e[19] = uint8_t(w.lfoDelay); e[20] = uint8_t(w.pmd); e[21] = uint8_t(w.amd); e[22] = w.filter.lfo ? 40 : 0;
    writeFilter (e + 26, w.filter, 0);
    writeFilter (e + 51, FilterD {}, 1);
    e[76] = clamp7 (w.filter.res); e[77] = sm (w.filter.vel, 3); e[78] = sm (w.filter.lfo ? 5 : 0, 3);
    e[79] = 0;
    e[80] = uint8_t(w.ar); e[81] = uint8_t(w.d1); e[82] = uint8_t(w.d2); e[83] = uint8_t(w.decay);
    e[84] = uint8_t(w.rr); e[85] = uint8_t(w.l2); e[86] = uint8_t(w.sus);
    e[96] = sm (w.vel, 3); e[98] = sm (w.ams, 3);
}

// ---------------------------------------------------------------- a voice
struct Voice {
    int mode = 5;                // 0-10 (see VoiceFileDisk: 3 = 1FM poly, 4 = 2FM poly, 5 = 1WM ... 8 = 1FM+1WM, 9 = 2FM+2WM, 10 = drums)
    std::string name;
    int volume = 110;
    FxD fx;
    std::vector<FmD> fm;
    std::vector<WmD> wm;
    std::vector<SwitchD> sw;     // per element, in element order (FM elements first)
    int bend = 2, vibrato = 64;  // pitch bend range; mod wheel vibrato depth
    int trim = 0;                // loudness trim in 0.75 dB steps: the voice volume first, then every element's level
    int porta = 0;               // portamento time (0 = off)
    struct Key { int wave = 0, level = 100, pan = 0, shift = 0, fine = 0; bool alt = false; };
    std::array<Key, 61> keys {}; // drum set, C1 (36) to C6 (96); wave 0 = silent
};

void writeVoice (uint8_t* v, size_t size, int slot, const Voice& d)
{
    std::fill (v, v + size, 0);
    v[0] = uint8_t(d.mode);
    for (int i = 0; i < 10; ++i) v[1 + i] = i < (int) d.name.size() ? uint8_t(d.name[(size_t) i]) : ' ';
    writeFx (v + 11, d.fx);
    std::memcpy (v + 40, kControllers, 26);
    v[40] = uint8_t(d.bend); v[43] = uint8_t(d.vibrato); v[61] = uint8_t(d.porta);
    // volume + trim are in 0.75 dB steps below full (127 = 0 dB); above full, the rest raises the element levels.
    // The voice volume byte follows the SY77's squared-law curve (as MIDI volume), so the dB value is converted.
    const int units = d.volume + d.trim, spill = std::max (0, units - 127);
    const double vdB = std::min (0, units - 127) * 0.75;
    const int vol = (int) std::lround (127.0 * std::pow (10.0, vdB / 40.0));
    v[63] = clamp7 (vol);
    if (d.mode == 10)
    {
        // what the SY77 keeps in a drum set's common bytes 40-63 (as found on real disks), then the 61 keys
        static const uint8_t drumCommon[24] = {2, 0, 1, 0x40, 12, 0x40, 1, 0, 13, 0x40, 12, 0, 10, 0, 2, 0, 0, 0, 2, 0, 1, 0, 3, 0x7F};
        std::memcpy (v + 40, drumCommon, 24);
        v[63] = clamp7 (vol);
        for (int i = 0; i < 61; ++i)
        {
            uint8_t* x = v + 66 + 7 * i;
            const auto& k = d.keys[(size_t) i];
            x[0] = uint8_t((k.wave > 0 ? 3 : 0) | (k.alt ? 0x40 : 0));
            x[1] = 0; x[2] = uint8_t(std::clamp (k.wave, 1, 112) - 1); x[3] = uint8_t(k.wave > 0 ? clamp7 (k.level + spill) : 0);
            x[4] = off64 (k.fine); x[5] = off64 (k.shift); x[6] = uint8_t(std::clamp (k.pan + 31, 0, 62));
        }
        return;
    }
    const int nElements = (int) (d.fm.size() + d.wm.size());
    for (int i = 0; i < nElements; ++i)
    {
        uint8_t* s = v + 66 + 9 * i;
        std::memcpy (s, kSwitch, 9);
        if (i < (int) d.sw.size())
        {
            const auto& w = d.sw[(size_t) i];
            s[0] = clamp7 (w.level + spill); s[1] = sm (w.detune, 3); s[2] = off64 (w.shift);
            s[3] = uint8_t(w.noteLo); s[4] = uint8_t(w.noteHi); s[5] = uint8_t(w.velLo); s[6] = uint8_t(w.velHi); s[7] = uint8_t(w.pan);
        }
    }
    size_t p = slot < 48 ? 84 : 102;
    for (auto& f : d.fm) { writeFm (v + p, f); p += FM_SZ; }
    for (auto& w : d.wm) { writeWm (v + p, w); p += WM_SZ; }
}

// ---------------------------------------------------------------- the 64 voices
// handy envelopes
OpD carrier (double ratio, int level, int ar, int d1, int l2, int d2, int sus, int rr, int vel = 2)
{
    OpD o; o.ratio = ratio; o.level = level; o.ar = ar; o.d1 = d1; o.l2 = l2; o.d2 = d2; o.sus = sus; o.rr = rr; o.vel = vel; o.rs = 2;
    return o;
}
OpD modulator (double ratio, int level, int ar, int d1, int l2, int d2, int sus, int rr, int vel = 3)
{
    // (levels are written 12 lower than they're used: measured against real SY77 voices, a modulator needs output
    // level ~105-120 for a clearly FM tone; writing them +12 here keeps the voice list readable)
    // Likewise a modulator's envelope holds near its peak and fades slowly (the brightness of an FM sound eases off over
    // half a second or more): the first decay level is written on a gentler scale (52 -> 59, 40 -> 55) and its rate slower.
    const int l2s = l2 > 0 ? 63 - (63 - l2) / 3 : 0;
    OpD o = carrier (ratio, level > 0 ? std::min (127, level + 12) : 0, ar, std::max (10, d1 - 8), l2s, d2, sus, rr, std::min (vel, 4));
    o.rs = 3; return o;
}
OpD off() { OpD o; o.level = 0; return o; }

WmD wave (int number, int ar = 63, int d1 = 63, int l2 = 63, int d2 = 63, int sus = 63, int decay = 0, int rr = 45, int vel = 3)
{
    WmD w; w.wave = number; w.ar = ar; w.d1 = d1; w.l2 = l2; w.d2 = d2; w.sus = sus; w.decay = decay; w.rr = rr; w.vel = vel; return w;
}
FilterD lpf (int cutoff, int res = 0, int env = 0, int decay = 20, int sus = 0, int vel = 2, int er = 63)
{
    FilterD f; f.mode = 1; f.cutoff = cutoff; f.res = res; f.env = env; f.decay = decay; f.sus = sus; f.vel = vel; f.er = er; return f;
}
SwitchD sw (int level = 127, int detune = 0, int shift = 0, int pan = 32) { SwitchD s; s.level = level; s.detune = detune; s.shift = shift; s.pan = pan; return s; }

Voice wmVoice (const char* name, WmD w, FxD fx, int volume = 110)
{
    Voice v; v.mode = 5; v.name = name; v.wm = {w}; v.sw = {sw()}; v.fx = fx; v.volume = volume; return v;
}
Voice wm2 (const char* name, WmD a, WmD b, SwitchD sa, SwitchD sb, FxD fx, int volume = 110)
{
    Voice v; v.mode = 6; v.name = name; v.wm = {a, b}; v.sw = {sa, sb}; v.fx = fx; v.volume = volume; return v;
}
Voice fm1 (const char* name, FmD f, FxD fx, int volume = 110)
{
    Voice v; v.mode = 3; v.name = name; v.fm = {f}; v.sw = {sw()}; v.fx = fx; v.volume = volume; return v;
}

// Wave numbers (the SY77's preset waves, 1-112)
enum W {
    Piano = 1, Trumpet, MuteTp, Horn, Flugel, Trombone, BrassW, FluteW, ClarinetW, TenorSax, AltoSax, GtrSteel, EGSngl, EGHumbk,
    EGHarmo, EGMute, EBass, Thumping, Popping, Fretless, WoodBass, Shamisen, Koto, Violin, Pizz, Strings, AnlgBass, AnlgBrs,
    Chorus, Texture1, Vib1, Marimba, Tubular, CeleWv, HarpsiWv, EPWv, PipeWv, OrganWv, TubaWv, PiccoWv, SSaxWv, BassonWv, RecoWv,
    MuteTpWv, GutWv, StrWv12, BassWv, CelloWv, ContraWv, XyloWv, GlockWv, HarpWv, SitarWv, StlDrmWv, MtReedWv, VoxAttack,
    AnlgSaw1, AnlgSaw2, Digital1, Digital2, Digital3, Pulse10, Pulse25, Pulse50, Tri, PianoNp, EPNp, VibeNp, DmpPiano,
    Bottle1, Bottle2, Bottle3, Tube, VocalGa, VocalBa, SaxTrans, BowTrans, Texture5, Texture6, Bamboo, CupEcho, DigiAtk, Texture3, Texture4,
    Water, Steam, Narrow, Airy, Texture2, Noise, BellMix, BreathVox, BD1, BD2, BD3, BD4, SD1, SD2, SD3, SDroll, Rim, Tom1, Tom2,
    HHclosed, HHopen, Crash, Ride, Claps, Cowbell, Tambrn, Shaker, AnalgPerc
};

const int kTrim[64] = {1, 3, 0, 2, 0, 9, 4, 5, -4, 11, 2, 6, 3, 3, 3, 14, -6, -4, -2, 4, -3, 2, 8, 10, 7, 5, 7, 0, -2, 8, 3, 7, -2, 8, 5, 6, 4, -7, -2, -6, 12, 0, 1, -5, -2, -14, -5, 16, 18, 22, 7, 5, 4, 10, -7, 28, -3, 19, 25, -4, 6, 12, -7, 15};

std::vector<Voice> voices()
{
    std::vector<Voice> b;

    // ---- I01-I16: keyboards and mallets ----
    {   // I01 grand piano: warm. The piano wave through a filter the hammer opens (wider when played hard), over a
        // soft, slowly fading FM body (fundamental and octave) that fills out the low end
        Voice v; v.mode = 8; v.name = "Grand Pno"; v.volume = 112; v.fx = hall (24, 19);
        FmD f; f.algNumber = 42;
        f.op[6] = modulator (1, 84, 63, 30, 40, 16, 0, 44, 3); f.op[5] = carrier (1, 120, 63, 26, 56, 14, 0, 40, 3);
        f.op[4] = off(); f.op[3] = carrier (2, 100, 63, 28, 52, 16, 0, 40, 3);
        f.op[2] = off(); f.op[1] = off();
        v.fm = {f};
        WmD w = wave (Piano, 63, 63, 63, 63, 63, 0, 42, 3); w.filter = lpf (58, 0, 30, 46, 4, 5);
        v.wm = {w}; v.sw = {sw (122), sw (127)};
        b.push_back (v);
    }
    {   // I02 bright piano: the piano wave wide open, with an FM layer on top that keeps it bright as it decays: a
        // ratio-1 pair driven hard (the hammer's edge) and a bell sparkle two octaves up
        Voice v; v.mode = 8; v.name = "Brite Pno"; v.volume = 110; v.fx = plate (20);
        FmD f; f.algNumber = 42;
        f.op[6] = modulator (1, 126, 63, 34, 48, 22, 0, 50, 5); f.op[5] = carrier (1, 127, 63, 30, 56, 18, 0, 44, 4);
        f.op[4] = modulator (3.5, 104, 63, 38, 36, 28, 0, 50, 5); f.op[3] = carrier (4, 120, 63, 32, 46, 22, 0, 44, 4);
        f.op[2] = off(); f.op[1] = off();
        v.fm = {f};
        WmD w = wave (Piano, 63, 63, 63, 63, 63, 0, 42, 3);
        v.wm = {w}; v.sw = {sw (127), sw (124)};
        b.push_back (v);
    }
    {   // I03 tine electric piano: the classic two-pair FM sound, a tine (14x) on top
        FmD f; f.algNumber = 42; f.fb = 0;
        f.op[6] = modulator (14, 92, 63, 50, 0, 40, 0, 50, 5);      // tine: a short bright knock
        f.op[5] = carrier (1, 122, 63, 30, 58, 18, 0, 40, 2);
        f.op[4] = modulator (1, 110, 63, 32, 54, 22, 0, 44, 6);     // body: barks when played hard
        f.op[3] = carrier (1, 120, 63, 30, 58, 18, 0, 40, 2); f.op[3].det = 3;
        f.op[2] = modulator (1, 102, 63, 32, 52, 22, 0, 44, 5);
        f.op[1] = carrier (1, 116, 63, 30, 58, 18, 0, 40, 2); f.op[1].det = -3;
        b.push_back (fm1 ("Tine EP", f, chorusHall (18, 45, 4, 30), 112));
    }
    {   // I04 reed electric piano: more bark when played hard
        FmD f; f.algNumber = 42; f.fb = 3;
        f.op[6] = modulator (1, 106, 63, 34, 50, 24, 0, 46, 7);
        f.op[5] = carrier (1, 122, 63, 32, 58, 20, 0, 40, 2);
        f.op[4] = modulator (3, 92, 63, 44, 0, 30, 0, 50, 6);
        f.op[3] = carrier (1, 116, 63, 32, 58, 20, 0, 40, 2); f.op[3].det = 4;
        f.op[2] = off(); f.op[1] = off();
        b.push_back (fm1 ("Reed EP", f, tremoloRoom (24, 30), 112));
    }
    {   // I05 suitcase: tine piano with a stereo tremolo
        FmD f = b[2].fm[0]; f.op[6].level = 96; f.op[4].level = 118; f.op[2].level = 110;
        b.push_back (fm1 ("Suitcase", f, tremoloRoom (20, 55), 112));
    }
    {   // I06 clavinet: bright, short, plucked
        FmD f; f.algNumber = 42; f.fb = 5;
        f.op[6] = modulator (3, 108, 63, 46, 52, 34, 46, 56, 5);
        f.op[5] = carrier (1, 127, 63, 40, 58, 30, 50, 54, 2);
        f.op[4] = modulator (1, 100, 63, 50, 48, 36, 40, 56, 5);
        f.op[3] = carrier (2, 120, 63, 44, 56, 32, 48, 54, 2);
        f.op[2] = off(); f.op[1] = off();
        b.push_back (fm1 ("Funk Keys", f, room (12), 112));
    }
    b.push_back (wmVoice ("Cembalo", wave (HarpsiWv, 63, 63, 63, 63, 63, 0, 50, 1), room (22), 108));
    {   // I08 vibes: the vibe wave with an FM bell shimmer and tremolo
        Voice v; v.mode = 8; v.name = "Vibraharp"; v.volume = 112; v.fx = tremoloRoom (18, 35);
        FmD f; f.algNumber = 42;
        f.op[6] = modulator (4, 96, 63, 40, 0, 30, 0, 40, 4); f.op[5] = carrier (1, 112, 63, 30, 58, 18, 0, 36, 3);
        f.op[4] = off(); f.op[3] = off(); f.op[2] = off(); f.op[1] = off();
        v.fm = {f}; v.wm = {wave (Vib1, 63, 63, 63, 63, 63, 0, 36, 3)}; v.sw = {sw (70), sw (127)};
        b.push_back (v);
    }
    b.push_back (wmVoice ("Wood Bars", wave (Marimba, 63, 63, 63, 63, 63, 0, 44, 3), room (20), 112));
    {   // I10 glass bells: inharmonic FM ratios
        FmD f; f.algNumber = 42; f.fb = 0;
        f.op[6] = modulator (3.5, 104, 63, 34, 54, 18, 0, 34, 4); f.op[5] = carrier (1, 120, 63, 28, 60, 16, 0, 32, 2);
        f.op[4] = modulator (7.0, 90, 63, 40, 40, 22, 0, 34, 4); f.op[3] = carrier (2, 108, 63, 30, 58, 17, 0, 32, 2);
        f.op[2] = modulator (1.41, 98, 63, 36, 50, 20, 0, 34, 4); f.op[1] = carrier (4, 96, 63, 32, 56, 18, 0, 32, 2);
        b.push_back (fm1 ("Glass Bell", f, hall (32, 23), 110));
    }
    b.push_back (wmVoice ("Tubular", wave (Tubular, 63, 63, 63, 63, 63, 0, 30, 2), hall (30, 23), 108));
    b.push_back (wmVoice ("Celeste", wave (CeleWv, 63, 63, 63, 63, 63, 0, 34, 2), hall (28), 112));
    {   // I13 drawbar organ: six sine partials (16', 8', 5 1/3', 4', 2 2/3', 2')
        FmD f; f.algNumber = 45;
        const double r[7] = {0, 0.5, 1, 1.5, 2, 3, 4};
        const int l[7] = {0, 122, 127, 108, 116, 98, 106};
        for (int k = 1; k <= 6; ++k) { f.op[k] = carrier (r[7 - k], l[7 - k], 63, 63, 63, 63, 63, 56, 0); f.op[k].rs = 0; }
        b.push_back (fm1 ("Drawbar Org", f, chorusHall (14, 45, 30, 35), 106));
    }
    {   // I14 percussive organ: drawbars plus a fading third-harmonic click
        FmD f = b.back().fm[0];
        f.op[1] = carrier (3, 118, 63, 36, 0, 36, 0, 56, 0);
        b.push_back (fm1 ("Perc Organ", f, chorusHall (14, 45, 30, 35), 106));
    }
    b.push_back (wm2 ("Church Org", wave (PipeWv, 60, 63, 63, 63, 63, 0, 36, 0), wave (OrganWv, 58, 63, 63, 63, 63, 0, 34, 0),
                       sw (127), sw (96, 0, 12), hall (38, 27), 104));
    b.push_back (wm2 ("Squeezebox", wave (MtReedWv, 56, 63, 63, 63, 63, 0, 50, 2), wave (MtReedWv, 56, 63, 63, 63, 63, 0, 50, 2),
                       sw (127, 3), sw (120, -3, 12), room (16), 106));

    // ---- I17-I32: strings, voices, brass, winds ----
    {   WmD a = wave (Strings, 46, 63, 63, 63, 63, 0, 38, 2); a.lfoSpeed = 0x48; a.pmd = 6; a.lfoDelay = 40;
        b.push_back (wm2 ("Strings", a, a, sw (127, 2), sw (122, -2), ensembleHall (28), 110)); }
    {   WmD a = wave (Strings, 34, 63, 63, 63, 63, 0, 30, 1); a.filter = lpf (104, 0, 0, 20, 0, 3);
        b.push_back (wm2 ("Slow Strng", a, a, sw (127, 3), sw (122, -3), ensembleHall (34), 112)); }
    b.push_back (wmVoice ("Pizz Str", wave (Pizz, 63, 63, 63, 63, 63, 0, 44, 3), hall (30), 112));
    {   WmD a = wave (Violin, 52, 63, 63, 63, 63, 0, 40, 3); a.lfoSpeed = 0x46; a.pmd = 12; a.lfoDelay = 60;
        b.push_back (wmVoice ("Fiddle", a, hall (26), 110)); }
    {   WmD a = wave (CelloWv, 52, 63, 63, 63, 63, 0, 40, 3); a.lfoSpeed = 0x44; a.pmd = 10; a.lfoDelay = 60;
        b.push_back (wmVoice ("Cello", a, hall (26), 110)); }
    b.push_back (wm2 ("Choir Aah", wave (Chorus, 42, 63, 63, 63, 63, 0, 34, 1), wave (VocalGa, 46, 63, 63, 63, 63, 0, 34, 1),
                       sw (127, 2), sw (110, -2), ensembleHall (36), 110));
    {   WmD a = wave (Trumpet, 60, 63, 63, 63, 63, 0, 48, 3); a.lfoSpeed = 0x48; a.pmd = 8; a.lfoDelay = 50;
        a.filter = lpf (100, 0, 16, 30, 0, 4, 63);
        b.push_back (wmVoice ("Trumpet", a, hall (24), 110)); }
    b.push_back (wm2 ("Brass Sect", wave (BrassW, 58, 63, 63, 63, 63, 0, 46, 3), wave (Horn, 56, 63, 63, 63, 63, 0, 46, 3),
                       sw (127, 2), sw (100, -2), hall (26), 110));
    {   // I25 FM brass: the modulators swell in after the note starts
        FmD f; f.algNumber = 42; f.fb = 4;
        f.op[6] = modulator (1, 114, 50, 40, 60, 36, 61, 44, 4); f.op[5] = carrier (1, 122, 54, 40, 62, 36, 60, 42, 2);
        f.op[4] = modulator (1, 110, 48, 40, 60, 36, 60, 44, 4); f.op[3] = carrier (1, 118, 54, 40, 62, 36, 60, 42, 2); f.op[3].det = 4;
        f.op[2] = modulator (1, 106, 48, 40, 60, 36, 60, 44, 4); f.op[1] = carrier (1, 116, 54, 40, 62, 36, 60, 42, 2); f.op[1].det = -4;
        f.pegL0 = -6; f.pegR1 = 46;
        b.push_back (fm1 ("FM Brass", f, hall (24), 110));
    }
    b.push_back (wmVoice ("Fr Horn", wave (Horn, 50, 63, 63, 63, 63, 0, 42, 3), hall (32), 112));
    b.push_back (wmVoice ("Trombone", wave (Trombone, 56, 63, 63, 63, 63, 0, 44, 3), hall (26), 112));
    {   WmD a = wave (FluteW, 54, 63, 63, 63, 63, 0, 44, 2); a.lfoSpeed = 0x4a; a.pmd = 10; a.lfoDelay = 50;
        b.push_back (wmVoice ("Flute Solo", a, hall (26), 112)); }
    b.push_back (wmVoice ("Clar Solo", wave (ClarinetW, 56, 63, 63, 63, 63, 0, 46, 2), hall (24), 112));
    {   WmD a = wave (TenorSax, 58, 63, 63, 63, 63, 0, 46, 3); a.lfoSpeed = 0x48; a.pmd = 8; a.lfoDelay = 60;
        b.push_back (wmVoice ("Tenor Reed", a, room (22), 110)); }
    {   WmD a = wave (AltoSax, 58, 63, 63, 63, 63, 0, 46, 3); a.lfoSpeed = 0x48; a.pmd = 8; a.lfoDelay = 60;
        b.push_back (wmVoice ("Alto Reed", a, room (22), 110)); }
    b.push_back (wmVoice ("Mute Tpt", wave (MuteTp, 60, 63, 63, 63, 63, 0, 46, 3), room (20), 112));

    // ---- I33-I48: guitars, basses, synth leads ----
    b.push_back (wmVoice ("Steel Gtr", wave (GtrSteel, 63, 63, 63, 63, 63, 0, 44, 3), chorusHall (18, 30, 4, 25), 112));
    b.push_back (wmVoice ("Clean Gtr", wave (EGSngl, 63, 63, 63, 63, 63, 0, 44, 3), chorusHall (20, 45, 4, 35), 112));
    b.push_back (wmVoice ("Drive Gtr", wave (EGHumbk, 63, 63, 63, 63, 63, 0, 44, 2), distRev(), 104));
    b.push_back (wmVoice ("Muted Gtr", wave (EGMute, 63, 63, 63, 63, 63, 0, 50, 3), room (14), 112));
    b.push_back (wmVoice ("Koto Pluck", wave (Koto, 63, 63, 63, 63, 63, 0, 40, 3), hall (26), 112));
    b.push_back (wmVoice ("Raga Sitar", wave (SitarWv, 63, 63, 63, 63, 63, 0, 38, 2), hall (24), 110));
    b.push_back (wmVoice ("Acous Bass", wave (WoodBass, 63, 63, 63, 63, 63, 0, 46, 3), room (10), 116));
    b.push_back (wmVoice ("Finger Bs", wave (EBass, 63, 63, 63, 63, 63, 0, 50, 3), room (8), 116));
    {   // I41 slap bass: thumb below velocity 100, pop above
        Voice v = wm2 ("Slap Bass", wave (Thumping, 63, 63, 63, 63, 63, 0, 50, 2), wave (Popping, 63, 63, 63, 63, 63, 0, 50, 2),
                        sw (127), sw (127), room (8), 116);
        v.sw[0].velHi = 99; v.sw[1].velLo = 100;
        b.push_back (v);
    }
    b.push_back (wmVoice ("Fretless", wave (Fretless, 63, 63, 63, 63, 63, 0, 46, 3), chorusHall (12, 35, 3, 30), 116));
    {   // I43 FM bass: a feedback stack into one carrier
        FmD f; f.algNumber = 11; f.fb = 5;
        f.op[6] = modulator (1, 98, 63, 40, 50, 34, 40, 50, 5);
        f.op[5] = modulator (2, 0, 63, 63, 63, 63, 63, 50, 0);
        f.op[4] = modulator (1, 102, 63, 40, 50, 32, 44, 50, 5);
        f.op[3] = modulator (1, 0, 63, 63, 63, 63, 63, 50, 0);
        f.op[2] = modulator (0.5, 100, 63, 36, 54, 30, 50, 50, 4);
        f.op[1] = carrier (0.5, 124, 63, 36, 60, 28, 56, 48, 2);
        b.push_back (fm1 ("FM Bass", f, room (6), 116));
    }
    {   WmD a = wave (AnlgBass, 63, 63, 63, 63, 63, 0, 52, 2); a.filter = lpf (70, 60, 30, 34, 4, 4);
        b.push_back (wmVoice ("Fat Bass", a, room (6), 116)); }
    {   WmD a = wave (AnlgSaw1, 63, 63, 63, 63, 63, 0, 46, 2); a.filter = lpf (84, 50, 24, 30, 10, 3);
        a.lfoSpeed = 0x4c; a.pmd = 6; a.lfoDelay = 70;
        Voice v = wm2 ("Saw Lead", a, a, sw (127, 4), sw (120, -4), echoHall(), 108); v.porta = 0; b.push_back (v); }
    {   WmD a = wave (Pulse50, 63, 63, 63, 63, 63, 0, 46, 2); a.filter = lpf (90, 30, 16, 30, 6, 3);
        a.lfoSpeed = 0x4c; a.pmd = 8; a.lfoDelay = 70;
        b.push_back (wmVoice ("Square Ld", a, echoHall(), 110)); }
    {   // I47 sync-style lead: a high, moving modulator on a feedback carrier
        FmD f; f.algNumber = 34; f.fb = 0;
        f.op[6] = modulator (5, 84, 63, 34, 56, 30, 50, 44, 3); f.op[5] = modulator (2, 104, 63, 36, 60, 30, 56, 44, 3);
        f.op[4] = carrier (1, 122, 63, 40, 63, 30, 62, 42, 1);
        f.op[3] = modulator (1, 104, 63, 40, 60, 30, 58, 44, 2); f.op[2] = modulator (1, 100, 63, 40, 60, 30, 58, 44, 2);
        f.op[1] = carrier (1, 118, 63, 40, 63, 30, 62, 42, 1); f.op[1].det = 6;
        f.lfoSpeed = 0x4c; f.lfoDelay = 70; f.pmd = 8;
        b.push_back (fm1 ("Sync Lead", f, echoHall(), 108));
    }
    b.push_back (wm2 ("Pan Pipe", wave (Bottle1, 54, 63, 63, 63, 63, 0, 42, 2), wave (Airy, 50, 36, 58, 30, 52, 0, 40, 2),
                       sw (127), sw (80), hall (30), 112));

    // ---- I49-I64: pads, layers, effects, drums (the larger memories) ----
    {   // I49 warm pad: a soft FM pad over strings and a breathy choir
        Voice v; v.mode = 9; v.name = "Warm Pad"; v.volume = 110; v.fx = ensembleHall (36);
        FmD f; f.algNumber = 42; f.fb = 2;
        f.op[6] = modulator (1, 106, 34, 30, 60, 30, 58, 32, 1); f.op[5] = carrier (1, 122, 36, 30, 63, 30, 63, 32, 1);
        f.op[4] = modulator (2, 98, 34, 30, 60, 30, 58, 32, 1); f.op[3] = carrier (1, 118, 36, 30, 63, 30, 63, 32, 1); f.op[3].det = 5;
        f.op[2] = off(); f.op[1] = off();
        FmD g = f; g.op[5].det = -5; g.op[3].det = -2;
        WmD s = wave (Strings, 32, 63, 63, 63, 63, 0, 30, 1); WmD c = wave (Chorus, 30, 63, 63, 63, 63, 0, 30, 1);
        v.fm = {f, g}; v.wm = {s, c}; v.sw = {sw (96), sw (96), sw (110), sw (84)};
        b.push_back (v);
    }
    {   // I50 glass pad: bell-like FM over a soft digital wave
        Voice v; v.mode = 9; v.name = "Glass Pad"; v.volume = 110; v.fx = chorusHall (34, 40, 2, 35);
        FmD f; f.algNumber = 42;
        f.op[6] = modulator (3.5, 100, 63, 34, 52, 26, 46, 32, 2); f.op[5] = carrier (1, 122, 40, 30, 63, 30, 62, 32, 1);
        f.op[4] = modulator (1, 92, 32, 30, 58, 30, 56, 32, 1); f.op[3] = carrier (2, 112, 36, 30, 63, 30, 62, 32, 1);
        f.op[2] = off(); f.op[1] = off();
        FmD g = f; g.op[5].det = 6; g.op[3].det = -6;
        v.fm = {f, g}; v.wm = {wave (Texture1, 30, 63, 63, 63, 63, 0, 30, 1), wave (Digital2, 28, 63, 63, 63, 63, 0, 30, 1)};
        v.sw = {sw (100), sw (100), sw (96), sw (70)};
        b.push_back (v);
    }
    {   Voice v; v.mode = 7; v.name = "Choir Pad"; v.volume = 112; v.fx = ensembleHall (40);
        v.wm = {wave (Chorus, 36, 63, 63, 63, 63, 0, 32, 1), wave (VocalGa, 36, 63, 63, 63, 63, 0, 32, 1),
                 wave (BreathVox, 34, 63, 63, 63, 63, 0, 32, 1), wave (Airy, 32, 63, 58, 63, 54, 0, 32, 1)};
        v.sw = {sw (120, 2), sw (110, -2), sw (90, 1), sw (60)};
        b.push_back (v);
    }
    {   Voice v; v.mode = 7; v.name = "Full Orch"; v.volume = 110; v.fx = hall (32, 23);
        v.wm = {wave (Strings, 44, 63, 63, 63, 63, 0, 36, 2), wave (BrassW, 50, 63, 63, 63, 63, 0, 40, 3),
                 wave (Horn, 46, 63, 63, 63, 63, 0, 38, 3), wave (FluteW, 50, 63, 63, 63, 63, 0, 40, 2)};
        v.sw = {sw (124), sw (88), sw (92), sw (70, 0, 12)};
        b.push_back (v);
    }
    b.push_back (wm2 ("Pno&Strng", wave (Piano, 63, 63, 63, 63, 63, 0, 42, 3), wave (Strings, 36, 63, 63, 63, 63, 0, 32, 1),
                       sw (127), sw (92), hall (28), 110));
    {   // I54 EP + pad
        Voice v; v.mode = 9; v.name = "EP Pad"; v.volume = 110; v.fx = chorusHall (30, 40, 3, 30);
        FmD ep = b[2].fm[0];
        FmD pad; pad.algNumber = 42;
        pad.op[6] = off(); pad.op[5] = carrier (1, 120, 30, 30, 63, 30, 63, 32, 1);
        pad.op[4] = modulator (1, 92, 30, 30, 60, 30, 58, 32, 1); pad.op[3] = carrier (2, 108, 30, 30, 63, 30, 63, 32, 1);
        pad.op[2] = off(); pad.op[1] = off();
        v.fm = {ep, pad}; v.wm = {wave (Strings, 30, 63, 63, 63, 63, 0, 30, 1), wave (Chorus, 28, 63, 63, 63, 63, 0, 30, 1)};
        v.sw = {sw (124), sw (84), sw (84), sw (70)};
        b.push_back (v);
    }
    {   WmD a = wave (AnlgSaw1, 36, 63, 63, 63, 63, 0, 30, 1); a.filter = lpf (78, 70); a.filter.lfo = true; a.lfoSpeed = 0x30; a.lfoDelay = 0;
        WmD c = a; c.wave = AnlgSaw2;
        b.push_back (wm2 ("Sweep Pad", a, c, sw (127, 3), sw (120, -3), chorusHall (34, 50, 2, 40), 112)); }
    {   // I56 bell pad
        Voice v; v.mode = 9; v.name = "Bell Pad"; v.volume = 110; v.fx = hall (36, 25);
        FmD bell = b[9].fm[0];
        FmD soft; soft.algNumber = 42;
        soft.op[6] = off(); soft.op[5] = carrier (1, 120, 30, 30, 63, 30, 63, 32, 1);
        soft.op[4] = modulator (2, 86, 30, 30, 60, 30, 58, 32, 1); soft.op[3] = carrier (1, 116, 30, 30, 63, 30, 63, 32, 1); soft.op[3].det = 6;
        soft.op[2] = off(); soft.op[1] = off();
        v.fm = {bell, soft}; v.wm = {wave (Strings, 34, 63, 63, 63, 63, 0, 32, 1), wave (BellMix, 63, 36, 56, 26, 0, 0, 30, 1)};
        v.sw = {sw (110), sw (90), sw (90), sw (60)};
        b.push_back (v);
    }
    b.push_back (wm2 ("Digi Pad", wave (Digital1, 32, 63, 63, 63, 63, 0, 30, 1), wave (Digital2, 32, 63, 63, 63, 63, 0, 30, 1),
                       sw (124, 3), sw (110, -3), chorusHall (36, 50, 2, 40), 112));
    {   Voice v; v.mode = 7; v.name = "Atmosphere"; v.volume = 112; v.fx = hall (45, 33);
        WmD air = wave (Airy, 30, 63, 63, 63, 63, 0, 30, 1); air.filter = lpf (96, 40); air.filter.lfo = true; air.lfoSpeed = 0x28;
        v.wm = {air, wave (Steam, 30, 63, 63, 63, 63, 0, 30, 1), wave (Texture1, 32, 63, 63, 63, 63, 0, 30, 1), wave (BellMix, 63, 36, 54, 28, 0, 0, 30, 1)};
        v.sw = {sw (110), sw (70, 0, 12), sw (110), sw (64, 0, 12)};
        b.push_back (v);
    }
    {   // I59 big brass: FM brass over sampled brass
        Voice v; v.mode = 9; v.name = "Big Brass"; v.volume = 110; v.fx = hall (26);
        FmD f = b[24].fm[0]; FmD g = f; for (int k = 1; k <= 6; ++k) g.op[k].det = -g.op[k].det;
        v.fm = {f, g}; v.wm = {wave (BrassW, 56, 63, 63, 63, 63, 0, 46, 3), wave (Trumpet, 58, 63, 63, 63, 63, 0, 46, 3)};
        v.sw = {sw (100), sw (96), sw (110), sw (86)};
        b.push_back (v);
    }
    {   WmD a = wave (AnlgBrs, 54, 63, 63, 63, 63, 0, 44, 2); a.filter = lpf (76, 30, 30, 26, 14, 4, 50);
        WmD c = wave (AnlgSaw2, 54, 63, 63, 63, 63, 0, 44, 2); c.filter = a.filter;
        b.push_back (wm2 ("Syn Brass", a, c, sw (127, 3), sw (110, -3), chorusHall (24, 40, 3, 30), 110)); }
    {   // I61 pluck: a short FM pluck over a filtered saw
        Voice v; v.mode = 8; v.name = "Pluck Arp"; v.volume = 112; v.fx = echoHall();
        FmD f; f.algNumber = 42; f.fb = 3;
        f.op[6] = modulator (2, 106, 63, 42, 0, 40, 0, 50, 4); f.op[5] = carrier (1, 122, 63, 36, 54, 32, 0, 48, 2);
        f.op[4] = off(); f.op[3] = off(); f.op[2] = off(); f.op[1] = off();
        WmD s = wave (AnlgSaw1, 63, 40, 54, 34, 0, 0, 48, 2); s.filter = lpf (70, 40, 34, 36, 0, 3);
        v.fm = {f}; v.wm = {s}; v.sw = {sw (127), sw (100)};
        b.push_back (v);
    }
    b.push_back (wm2 ("Rain Drops", wave (Water, 63, 63, 63, 63, 63, 0, 34, 2), wave (BellMix, 63, 36, 56, 26, 0, 0, 30, 2),
                       sw (127), sw (70, 0, 12), hall (44, 31), 112));
    {   WmD a = wave (Noise, 32, 63, 63, 63, 63, 0, 34, 0); a.filter = lpf (80, 90); a.filter.lfo = true; a.lfoSpeed = 0x20;
        b.push_back (wmVoice ("Wind", a, hall (40, 31), 110)); }
    {   // I64 drum kit: General MIDI key layout where the waves allow (C1 kick, D1 snare, F#1 closed hi-hat ...)
        Voice v; v.mode = 10; v.name = "Drum Kit"; v.volume = 116; v.fx = room (14);
        auto key = [&] (int note, int w, int level = 100, int pan = 0, int shift = 0, bool alt = false) {
            auto& k = v.keys[(size_t) (note - 36)]; k.wave = w; k.level = level; k.pan = pan; k.shift = shift; k.alt = alt; };
        key (35 + 1, BD1, 116);            // C1  kick
        key (37, Rim, 96, -4);             // C#1 side stick
        key (38, SD1, 110);                // D1  snare
        key (39, Claps, 100, 6);           // D#1 hand clap
        key (40, SD2, 106);                // E1  snare 2
        key (41, Tom2, 108, -14, -5);      // F1  low floor tom
        key (42, HHclosed, 92, 10, 0, true);   // F#1 closed hi-hat
        key (43, Tom2, 108, -10, -2);      // G1  floor tom
        key (44, HHclosed, 84, 10, -3, true);  // G#1 pedal hi-hat
        key (45, Tom2, 106, -4, 1);        // A1  low tom
        key (46, HHopen, 90, 10, 0, true); // A#1 open hi-hat
        key (47, Tom1, 106, 2, -2);        // B1  low-mid tom
        key (48, Tom1, 106, 6, 0);         // C2  high-mid tom
        key (49, Crash, 96, -10);          // C#2 crash
        key (50, Tom1, 104, 12, 3);        // D2  high tom
        key (51, Ride, 90, 14);            // D#2 ride
        key (52, Crash, 92, 12, -2);       // E2  crash 2
        key (53, Ride, 94, 14, 2);         // F2  ride bell
        key (54, Tambrn, 88, -12);         // F#2 tambourine
        key (55, Crash, 90, -14, 3);       // G2  splash
        key (56, Cowbell, 92, 8);          // G#2 cowbell
        key (57, Crash, 94, 14, -1);       // A2  crash 3
        key (58, Shaker, 84, 16);          // A#2 shaker
        key (59, Ride, 88, 14, -1);        // B2  ride 2
        key (60, BD2, 112);                // C3  kick 2
        key (61, BD3, 112); key (62, BD4, 112);
        key (63, SD3, 106); key (64, SDroll, 100);
        key (65, AnalgPerc, 100, -8); key (66, AnalgPerc, 100, 8, 5);
        // G3 up: Latin percussion in the General MIDI places, then an electronic set to C6, so all 61 keys play
        key (67, Cowbell, 90, 12, 7);      // G3  high agogo
        key (68, Cowbell, 90, 8, 3);       // G#3 low agogo
        key (69, Shaker, 84, -10, 3);      // A3  cabasa
        key (70, Shaker, 86, 10);          // A#3 maracas
        key (71, Bottle1, 84, -14, 12);    // B3  short whistle
        key (72, Bottle2, 84, -14, 12);    // C4  long whistle
        key (73, Shaker, 86, 14, -5);      // C#4 short guiro
        key (74, SDroll, 84, 14, 6);       // D4  long guiro
        key (75, Rim, 92, 8, 10);          // D#4 claves
        key (76, Bamboo, 92, 6, 5);        // E4  high wood block
        key (77, Bamboo, 92, -6);          // F4  low wood block
        key (78, Texture5, 86, -8, 3);         // F#4 mute cuica
        key (79, Texture5, 86, -8);            // G4  open cuica
        key (80, BellMix, 80, 12, 12);     // G#4 mute triangle
        key (81, BellMix, 82, 12, 12);     // A4  open triangle
        key (82, Shaker, 84, 4, 4);        // A#4 shaker
        key (83, Tambrn, 84, -4, 5);       // B4  jingle bell
        key (84, BellMix, 80, 10, 7);      // C5  bell tree
        key (85, Rim, 90, -6, 5);          // C#5 castanets
        key (86, Tom2, 104, -10, -9);      // D5  mute surdo
        key (87, Tom2, 106, -6, -7);       // D#5 open surdo
        key (88, AnalgPerc, 110, 0, -12);  // E5  analog kick
        key (89, AnalgPerc, 100, -6, -5);  // F5  analog tom
        key (90, AnalgPerc, 96, 6, 12);    // F#5 analog zap
        key (91, BD3, 112);                // G5  kick 3
        key (92, SD2, 104, 0, 3);          // G#5 tight snare
        key (93, Claps, 98, -6, 4);        // A5  high clap
        key (94, HHclosed, 88, -10, 4, true);  // A#5 tight closed hi-hat
        key (95, HHopen, 86, -10, 4, true);    // B5  tight open hi-hat
        key (96, Crash, 90, 0, 5);         // C6  short crash
        v.keys[0].wave = BD1; v.keys[0].level = 116;   // C1
        b.push_back (v);
    }
    // layer balance: supporting layers (a second section, a shimmer, a breath) sat too far under the main element to be
    // heard (element levels are 0.75 dB a step). Measured element by element on Evenkeel's wave ROM and set to 6-12 dB
    // under the loudest element: {voice index, element, level change}.
    static const int kLayerFix[][3] = {{7, 0, 57}, {7, 1, -6}, {14, 1, 19}, {21, 1, 10}, {23, 1, 11}, {47, 0, -11}, {47, 1, 47}, {48, 3, 13}, {49, 3, 18}, {50, 1, 16}, {50, 2, 20}, {50, 3, 60}, {51, 1, 31}, {51, 2, 23}, {51, 3, 36}, {52, 1, 22}, {53, 1, 29}, {53, 2, 23}, {53, 3, 32}, {55, 3, 31}, {57, 1, 36}, {57, 3, 41}, {58, 3, 11}, {60, 1, 8}, {61, 1, 40}};
    for (const auto& f : kLayerFix)
        if (f[0] < (int) b.size() && f[1] < (int) b[(size_t) f[0]].sw.size())
            b[(size_t) f[0]].sw[(size_t) f[1]].level = std::clamp (b[(size_t) f[0]].sw[(size_t) f[1]].level + f[2], 0, 127);
    // Some preset waves sound an octave off the key on the original (WaveBank::presetOctave: the guitars and basses an
    // octave down, the piccolo an octave up...), and Evenkeel's waves now do too. These voices were made with every wave
    // at the key, so their elements are shifted to keep them where they were made.
    for (auto& v : b)
        for (size_t k = 0; k < v.wm.size(); ++k) {
            const int oct = WaveBank::presetOctave (v.wm[k].wave - 1);
            if (oct == 0) continue;
            const size_t e = v.fm.size() + k;
            if (v.sw.size() <= e) v.sw.resize (e + 1, sw());
            v.sw[e].shift -= 12 * oct;
        }
    // loudness: measured (tools/bank_test --calibrate) so sustained voices sit near -30 dB and decaying ones near -36 dB
    // for a held middle C at velocity 100, the level of the SY77 voices on real disks in Evenkeel
    for (size_t k = 0; k < b.size() && k < 64; ++k) b[k].trim = kTrim[k];
    return b;
}

// ---------------------------------------------------------------- the multis
void writeMulti (uint8_t* m, const char* name, const int voicesForParts[16], const FxD& fx)
{
    std::fill (m, m + MULTI_SZ, 0);
    for (int i = 0; i < 20; ++i) m[i] = i < (int) std::strlen (name) ? uint8_t(name[i]) : ' ';
    writeFx (m + 20, fx);
    for (int c = 0; c < 16; ++c)
    {
        uint8_t* x = m + 58 + 7 * c;
        x[0] = 0x43; x[1] = 0; x[2] = uint8_t(voicesForParts[c]); x[3] = 100; x[4] = 64; x[5] = 64; x[6] = 32;
    }
}
} // namespace

std::vector<uint8_t> make()
{
    Bytes d (kImage, 0xFF);
    const char hdr[] = "SY1 SYNALL";
    std::memcpy (d.data(), hdr, 10);
    const uint8_t tail[6] = {0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12};
    std::memcpy (d.data() + 10, tail, 6);
    const std::string title = "EVENKEEL INTERNAL BANK " + std::string (kVersion);
    for (int i = 0; i < 40; ++i) d[0x20 + (size_t) i] = i < (int) title.size() ? uint8_t(title[(size_t) i]) : ' ';
    // system settings: the SY77's factory settings (service manual, test 48 "Factory Set"), in the order of the MIDI
    // data format's system setup table: note shift +0, fine tuning +0, fixed velocity off, velocity curve normal,
    // assignable wheel 13, assignable foot switch 65, edit confirm on, keyboard transmit channel 1, voice receive channel
    // omni, local on, device number all, note on/off all, bulk protect on, program change normal
    const uint8_t sys[24] = {0x40, 0x40, 0, 0, 0x0d, 0x41, 1, 0, 0x10, 1, 0x11, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    std::memcpy (d.data() + 0x48, sys, 24);
    // micro tuning tables I1 and I2: unused (equal temperament), blank names
    std::fill (d.begin() + 0x200, d.begin() + 0x800, 0);
    for (size_t t : {size_t (0x200), size_t (0x310)}) std::fill (d.begin() + (long) (t + 256), d.begin() + (long) (t + 266), ' ');
    // 32 pan memories: as the SY77's factory set leaves them, copies of preset pans P1-P32 (service manual, test 48)
    std::fill (d.begin() + 0x800, d.begin() + 0xEC0, 0);
    for (int p = 0; p < 32; ++p)
    {
        const evk::PanMemory& m = evk::presetPan (p);
        uint8_t* b = d.data() + 0x800 + 27 * (size_t) p;
        b[0] = uint8_t (m.source); b[1] = uint8_t (m.depth); b[2] = uint8_t (m.hold);
        for (int i = 0; i < 4; ++i) b[3 + i] = uint8_t (m.R[i]);
        for (int i = 0; i < 2; ++i) b[7 + i] = uint8_t (m.RR[i]);
        for (int i = 0; i < 5; ++i) b[9 + i] = uint8_t (std::clamp (m.L[i] + 32, 0, 63));
        for (int i = 0; i < 2; ++i) b[14 + i] = uint8_t (std::clamp (m.RL[i] + 32, 0, 63));
        b[16] = uint8_t (m.loop);
        for (int i = 0; i < 10; ++i) b[17 + i] = uint8_t (i < (int) m.name.size() ? m.name[(size_t) i] : ' ');
    }
    // voices
    const auto vs = voices();
    for (int k = 0; k < 64 && k < (int) vs.size(); ++k)
    {
        const size_t off = k < 48 ? VOICE_A + SIZE_A * (size_t) k : VOICE_B + SIZE_B * (size_t) (k - 48);
        writeVoice (d.data() + off, k < 48 ? SIZE_A : SIZE_B, k, vs[(size_t) k]);
    }
    // multis: 1 a band (the drums on part 10), the others parts 1-16 = voices in order, drums on 10
    const char* names[16] = {"Evenkeel Band", "Keys and Strings", "Brass and Winds", "Guitars and Bass", "Pads and Bells",
                             "Synth Set", "Orchestra", "Init Multi 8", "Init Multi 9", "Init Multi 10", "Init Multi 11",
                             "Init Multi 12", "Init Multi 13", "Init Multi 14", "Init Multi 15", "Init Multi 16"};
    const int band[16] = {0, 39, 16, 48, 23, 44, 32, 9, 13, 63, 2, 21, 27, 45, 57, 60};
    const int sets[6][16] = {
        {0, 2, 16, 17, 18, 12, 9, 10, 52, 63, 7, 11, 14, 19, 20, 21},
        {22, 23, 24, 25, 26, 27, 28, 29, 30, 63, 31, 58, 59, 16, 38, 1},
        {32, 33, 34, 35, 36, 37, 38, 39, 40, 63, 41, 42, 43, 0, 16, 2},
        {48, 49, 50, 53, 54, 55, 56, 57, 9, 63, 62, 61, 2, 0, 16, 38},
        {44, 45, 46, 42, 43, 59, 60, 54, 56, 63, 57, 61, 62, 48, 49, 2},
        {51, 16, 17, 18, 19, 20, 22, 24, 25, 63, 26, 27, 28, 10, 11, 0}};
    for (int m = 0; m < 16; ++m)
    {
        int parts[16];
        for (int c = 0; c < 16; ++c) parts[c] = m == 0 ? band[c] : (m <= 6 ? sets[m - 1][c] : (c == 9 ? 63 : c));
        writeMulti (d.data() + MULTI0 + MULTI_SZ * (size_t) m, names[m], parts, hall (24));
    }
    // the name directory after the voices: 64 voice names, then 16 multi names
    for (int k = 0; k < 64; ++k)
    {
        const size_t off = k < 48 ? VOICE_A + SIZE_A * (size_t) k : VOICE_B + SIZE_B * (size_t) (k - 48);
        std::memcpy (d.data() + 0x10000 + 10 * (size_t) k, d.data() + off + 1, 10);
    }
    for (int m = 0; m < 16; ++m) std::memcpy (d.data() + 0x10280 + 20 * (size_t) m, d.data() + MULTI0 + MULTI_SZ * (size_t) m, 20);
    std::fill (d.begin() + 0x103C0, d.end(), 0);
    return d;
}

// ---------------------------------------------------------------- fresh elements, for the Mode and Initialize jobs
void initFmElement (uint8_t* e)
{
    FmD f; f.algNumber = 1;                      // one sine carrier (operator 1), the other operators silent
    f.op[1] = carrier (1.0, 127, 63, 63, 63, 63, 63, 45);
    for (int k = 2; k <= 6; ++k) f.op[k] = off();
    writeFm (e, f);
}
void initWmElement (uint8_t* e) { writeWm (e, wave (Piano)); }
void initSwitch (uint8_t* s) { std::memcpy (s, kSwitch, 9); }
void initControllers (uint8_t* c) { std::memcpy (c, kControllers, 26); }
void drumBody (uint8_t* v, size_t size)
{
    // the Evenkeel Drum Kit's common bytes 40-62 and its 61 keys (I64 in the bank)
    static const std::vector<uint8_t> img = make();
    const size_t at = VOICE_B + SIZE_B * 15;
    std::memcpy (v + 40, img.data() + at + 40, 23);
    std::memcpy (v + 66, img.data() + at + 66, std::min<size_t> (size - 66, 61 * 7));
}


// ---- the SY77's factory preset banks, and the Evenkeel voice that stands in for each ----
namespace {
struct Stand { const char* factory; const char* standIn; };
const Stand kPreset[2][64] = {
    {
        {"GrandPiano", "Grand Pno"},
        {"Arianne", "EP Pad"},
        {"Dyno E.Pno", "Tine EP"},
        {"Alto Sax", "Alto Reed"},
        {"BrasChoral", "Big Brass"},
        {"Folk 1 Gtr", "Steel Gtr"},
        {"Triton", "Sweep Pad"},
        {"FrenchHorn", "Fr Horn"},
        {"MW2TackPno", "Brite Pno"},
        {"Wood Bass", "Acous Bass"},
        {"ChamberStr", "Strings"},
        {"Jazz Organ", "Perc Organ"},
        {"Nasty Saw", "Saw Lead"},
        {"Metamonics", "Bell Pad"},
        {"Itopia", "Atmosphere"},
        {"Wild Sing", "Choir Pad"},
        {"Dyna Grand", "Grand Pno"},
        {"MW2 Grand", "Brite Pno"},
        {"8ba Piano", "Grand Pno"},
        {"Rock Piano", "Brite Pno"},
        {"Chorus Pno", "Suitcase"},
        {"BigChordEP", "Tine EP"},
        {"Ice Piano", "Glass Bell"},
        {"Dark E.Pno", "Reed EP"},
        {"Wet Clavi", "Funk Keys"},
        {"TightClavi", "Funk Keys"},
        {"Celesta", "Celeste"},
        {"Harpsichrd", "Cembalo"},
        {"Full Organ", "Perc Organ"},
        {"Pipe Organ", "Church Org"},
        {"Solo Trmpt", "Trumpet"},
        {"DualTrmpts", "Trumpet"},
        {"Mute Trmpt", "Mute Tpt"},
        {"FlugelHorn", "Trumpet"},
        {"Big Band", "Brass Sect"},
        {"Brass1 Sct", "Brass Sect"},
        {"1980 Brass", "Syn Brass"},
        {"Star Brass", "Big Brass"},
        {"Anna Brass", "Syn Brass"},
        {"BrashBrass", "FM Brass"},
        {"Soft Brass", "Fr Horn"},
        {"DigiSwpBrs", "Syn Brass"},
        {"Brass2 Sct", "Brass Sect"},
        {"Soft Sax", "Tenor Reed"},
        {"Tenor Sax", "Tenor Reed"},
        {"Flute", "Flute Solo"},
        {"Clarinet", "Clar Solo"},
        {"Reed Piper", "Pan Pipe"},
        {"Tutti Orch", "Full Orch"},
        {"Trad E.Pno", "Tine EP"},
        {"Full E.Pno", "Suitcase"},
        {"Bop Organ", "Perc Organ"},
        {"Warm Organ", "Perc Organ"},
        {"Deep Organ", "Church Org"},
        {"Pan Flute", "Pan Pipe"},
        {"MW2Feedbck", "Drive Gtr"},
        {"Distort5th", "Drive Gtr"},
        {"Thumb Bass", "Slap Bass"},
        {"Sync Bass", "FM Bass"},
        {"FullString", "Strings"},
        {"WideString", "Slow Strng"},
        {"ConvoStrgs", "Strings"},
        {"Oh Choir", "Choir Aah"},
        {"Orchestra", "Full Orch"}
    },
    {
        {"SaxSection", "Tenor Reed"},
        {"Folk 2 Gtr", "Steel Gtr"},
        {"Humbucker", "Clean Gtr"},
        {"SingleCoil", "Clean Gtr"},
        {"12stGuitar", "Steel Gtr"},
        {"Guit Guitar", "Drive Gtr"},
        {"Mute E.Gtr", "Muted Gtr"},
        {"JazzGuitar", "Clean Gtr"},
        {"Pick Bass", "Finger Bs"},
        {"Fretless B", "Fretless"},
        {"FingerBass", "Finger Bs"},
        {"Syn Bass", "FM Bass"},
        {"Plastic Bs", "Fat Bass"},
        {"Mini Bass", "Fat Bass"},
        {"Boppa Bass", "FM Bass"},
        {"BreathBass", "Fat Bass"},
        {"Violin", "Fiddle"},
        {"Pizzicato", "Pizz Str"},
        {"Contrabass", "Acous Bass"},
        {"Air Cello", "Cello"},
        {"SilkString", "Slow Strng"},
        {"Obie Strgs", "Warm Pad"},
        {"SizleStrgs", "Strings"},
        {"Ah Choir", "Choir Aah"},
        {"Spirits", "Choir Pad"},
        {"Chor Meist", "Choir Aah"},
        {"Vibes", "Vibraharp"},
        {"Marimba", "Wood Bars"},
        {"Pluck Echo", "Pluck Arp"},
        {"Bah Mallet", "Wood Bars"},
        {"Oz Hammer", "Tubular"},
        {"Ice Chime", "Glass Bell"},
        {"Shamisen", "Koto Pluck"},
        {"Koto", "Koto Pluck"},
        {"Sitar", "Raga Sitar"},
        {"Steel Drum", "Wood Bars"},
        {"Harp", "Pluck Arp"},
        {"Accordion", "Squeezebox"},
        {"Harmonica", "Squeezebox"},
        {"Harpomatic", "Pluck Arp"},
        {"Ravi Clavi", "Funk Keys"},
        {"Forest", "Atmosphere"},
        {"Satin Bell", "Bell Pad"},
        {"Mr.Lucky", "Square Ld"},
        {"Mini Lead!", "Square Ld"},
        {"Keytar", "Sync Lead"},
        {"SoloFlight", "Saw Lead"},
        {"Wayfarer", "Glass Pad"},
        {"Brass Orch", "Big Brass"},
        {"Millenium!", "Digi Pad"},
        {"Catharsis", "Sweep Pad"},
        {"MethylMist", "Atmosphere"},
        {"Voyager", "Glass Pad"},
        {"Inferno", "Saw Lead"},
        {"Valkyrie", "Full Orch"},
        {"Syren Song", "Choir Pad"},
        {"Anna Sweep", "Sweep Pad"},
        {"SyncanSyn", "Sync Lead"},
        {"AnnaPad", "Warm Pad"},
        {"Gosh!", "Digi Pad"},
        {"Debonair", "EP Pad"},
        {"HiddenRing", "Bell Pad"},
        {"Drum 1", "Drum Kit"},
        {"Drum 2", "Drum Kit"}
    }};
}

std::string factoryPresetName(int bank, int number) {
    if (bank < 1 || bank > 2 || number < 1 || number > 64) return {};
    return kPreset[bank - 1][number - 1].factory;
}
std::string presetStandInName(int bank, int number) {
    if (bank < 1 || bank > 2 || number < 1 || number > 64) return {};
    return kPreset[bank - 1][number - 1].standIn;
}

} // namespace evk::bank
