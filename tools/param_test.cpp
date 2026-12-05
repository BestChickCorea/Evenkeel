// SPDX-License-Identifier: AGPL-3.0-or-later
// Self-test for editing (every parameter in the table, on every FM element / voice of the given disks):
//  - the table itself: unique ids, no two parameters share a bit, every choice list matches its range;
//  - a write reads back, changes only that parameter's bits (one byte, other fields in the byte untouched),
//    every other parameter keeps its value, and the decoder agrees for the core controls;
//  - writing the old value back restores the file exactly;
//  - save + reload keeps the edit, revert restores.
#include "../core/VoiceParams.h"
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <algorithm>
using namespace evk;

static int decodedValue(const Voice& v, int ei, const ParamDef& p) {     // independent check through the decoder
    if (v.isDrumSet) {
        const DrumKey& k = v.drumKeys[size_t(ei)];
        if (p.id == "dWave") return k.wave;  if (p.id == "dLevel") return k.level;  if (p.id == "dShift") return k.noteShift;
        if (p.id == "dFine") return k.fine;  if (p.id == "dPan") return k.pan;      if (p.id == "dAlt") return k.alternate;
        if (p.id == "dOut1") return k.out1;  if (p.id == "dOut2") return k.out2;
        return -9999;
    }
    if (v.elements[size_t(ei)].type == Element::Type::WM) {
        const WmElement& a = v.elements[size_t(ei)].wm;
        if (p.id == "sWave") return a.wave;  if (p.id == "sFine") return a.fine;  if (p.id == "sR1") return a.R[0];
        if (p.id == "sL3") return a.L3;      if (p.id == "sVel") return a.velSens; if (p.id == "sAms") return a.ams;
        if (p.id == "sf1Cutoff") return a.filter[0].cutoff; if (p.id == "sf2Level4") return a.filter[1].L[4];
        if (p.id == "sOff2") return a.os[1]; if (p.id == "sLfoSpeed") return a.lfoSpeed; if (p.id == "sPegL0") return a.pegL[0];
        if (p.id == "sEgMode") return a.egMode; if (p.id == "sResonance") return a.resonance;
        return -9999;
    }
    const Element& e = v.elements[size_t(ei)];
    const FmElement& a = e.fm;
    const std::string& id = p.id;
    if (p.scope == ParamDef::Scope::Operator && p.core()) {
        const Operator& o = a.byNumber(p.op);
        if (id.find("Level") != std::string::npos) return o.tl;
        if (id.find("Coarse") != std::string::npos) return o.fpc;
        if (id.find("Fine") != std::string::npos) return o.fpf;
        if (id.find("Detune") != std::string::npos) return o.fpd;
        if (id.find("Wave") != std::string::npos) return o.pwave;
        if (id.find("Attack") != std::string::npos) return o.R[0];
        if (id.find("Release") != std::string::npos) return o.RR[0];
    }
    if (id == "lfoSpeed") return a.lfoSpeed;   if (id == "lfoDelay") return a.lfoDelay; if (id == "lfoWave") return a.lfoWave;
    if (id == "lfoPmd") return a.lfoPmd;       if (id == "lfoAmd") return a.lfoAmd;     if (id == "lfoFmd") return a.lfoFmd;
    if (id == "subSpeed") return a.subSpeed;   if (id == "subPmd") return a.subPmd;
    if (id == "pegL0") return a.pegL[0];       if (id == "pegR1") return a.pegR[0];     if (id == "pegRange") return a.pegRange;
    if (id == "f1Type") return a.filter[0].mode; if (id == "f1Cutoff") return a.filter[0].cutoff; if (id == "f1Control") return a.filter[0].control;
    if (id == "f1Rate1") return a.filter[0].R[0]; if (id == "f1Level1") return a.filter[0].L[1]; if (id == "resonance") return a.resonance;
    if (id == "f2Type") return a.filter[1].mode; if (id == "f2Cutoff") return a.filter[1].cutoff; if (id == "filterVel") return a.filterVelSens;
    if (id == "elementLevel") return e.sw.level;
    return -9999;   // not checked through the decoder
}

static int tableCheck() {
    int fails = 0;
    const auto& ps = allParams();
    std::set<std::string> ids;
    std::map<std::pair<int, std::pair<int, int>>, std::string> bitOwner;   // (scope, op, byte) bit -> id
    for (const auto& p : ps) {
        if (!ids.insert(p.id).second) { ++fails; std::printf("duplicate id %s\n", p.id.c_str()); }
        if (p.show == ParamDef::Show::Choice && int(p.choices.size()) != p.max - p.min + 1) {
            ++fails; std::printf("%s: %zu choices for range %d..%d\n", p.id.c_str(), p.choices.size(), p.min, p.max);
        }
        if (p.name.empty() || p.label.empty() || p.job.empty() || p.section.empty()) { ++fails; std::printf("%s: missing text\n", p.id.c_str()); }
        for (int b = p.shift; b < p.shift + p.bits; ++b) {
            auto key = std::make_pair(int(p.scope) * 10 + p.op, std::make_pair(p.offset, b));
            auto it = bitOwner.find(key);
            if (it != bitOwner.end()) { ++fails; std::printf("%s and %s share a bit\n", p.id.c_str(), it->second.c_str()); }
            else bitOwner[key] = p.id;
        }
    }
    for (const auto& id : {"lfoSpeed", "subSpeed", "pegL0", "f1Cutoff", "resonance", "elementLevel", "op1Level", "op6Release"})
        if (findParam(id) < 0) { ++fails; std::printf("core id %s missing\n", id); }
    std::printf("%zu parameters (%zu core) in %zu jobs\n", ps.size(),
                size_t(std::count_if(ps.begin(), ps.end(), [](const ParamDef& p) { return p.core(); })), editJobs().size());
    return fails;
}

int main(int argc, char** argv) {
    int fails = tableCheck(), checks = 0, outOfRange = 0;
    const auto& params = allParams();
    for (int f = 1; f < argc; ++f) {
        DiskImage d; std::string err;
        if (!DiskImage::load(argv[f], d, err)) { std::printf("%s: %s\n", argv[f], err.c_str()); continue; }
        for (int vi = 0; vi < int(d.voices.size()); ++vi) {
            const Voice& vv = d.voices[size_t(vi)];
            if (!vv.decoded) continue;
            // elements (FM and sample), or for drum sets the 61 keys
            const int nel = vv.isDrumSet ? int(vv.drumKeys.size()) : int(vv.elements.size());
            for (int ei = 0; ei < nel; ++ei) {
                const bool fm = !vv.isDrumSet && vv.elements[size_t(ei)].type == Element::Type::FM;
                for (const auto& p : params) {
                    using Sc = ParamDef::Scope;
                    if (p.multi()) continue;                          // multis are checked below
                    if (p.scope == Sc::Common && ei != 0) continue;   // voice-wide: once per voice
                    const bool applies = p.scope == Sc::Common || (vv.isDrumSet ? p.scope == Sc::DrumKey
                        : p.scope == Sc::Switch || (fm ? (p.scope == Sc::Element || p.scope == Sc::Operator) : p.scope == Sc::Sample));
                    int before = 0;
                    if (!getParam(d, vi, ei, p, before)) {
                        if (!applies || (vv.isDrumSet && p.scope == Sc::Common)) continue;
                        ++fails; std::printf("get failed %s\n", p.id.c_str()); continue;
                    }
                    if (!applies) { ++fails; std::printf("%s applies where it shouldn't (voice %d)\n", p.id.c_str(), vi + 1); continue; }
                    const long at = paramByteIndex(d, vi, ei, p);
                    const int rawField = (d.raw[size_t(at)] >> p.shift) & ((1 << p.bits) - 1);
                    const int dv = p.scope == ParamDef::Scope::Common ? -9999 : decodedValue(d.voices[size_t(vi)], ei, p);
                    if (dv != -9999 && dv != before) { ++fails; std::printf("decoder disagrees: %s voice %d: %d vs %d\n", p.id.c_str(), vi + 1, dv, before); }
                    // values of all other params on this element, to prove they don't move
                    std::vector<int> others(params.size(), -9999);
                    for (size_t k = 0; k < params.size(); ++k) if (!params[k].multi()) getParam(d, vi, ei, params[k], others[k]);
                    const int target = before == p.max ? p.min : before + 1;
                    const auto snapshot = d.raw;
                    setParam(d, vi, ei, p, target);
                    int after = 0; getParam(d, vi, ei, p, after);
                    size_t diffs = 0; for (size_t i = 0; i < d.raw.size(); ++i) diffs += d.raw[i] != snapshot[i];
                    const int mask = ((1 << p.bits) - 1) << p.shift;
                    const bool otherBitsKept = (d.raw[size_t(at)] & ~mask) == (snapshot[size_t(at)] & ~mask);
                    const int dv2 = p.scope == ParamDef::Scope::Common ? -9999 : decodedValue(d.voices[size_t(vi)], ei, p);
                    if (after != target || (dv2 != -9999 && dv2 != target) || diffs != 1 || !otherBitsKept || !d.voiceEdited(vi)) {
                        ++fails; std::printf("edit failed %s voice %d: wrote %d read %d decoded %d bytes changed %zu\n",
                                             p.id.c_str(), vi + 1, target, after, dv2, diffs);
                    }
                    for (size_t k = 0; k < params.size(); ++k) {
                        if (&params[k] == &p || params[k].multi()) continue;
                        int now = -9999; getParam(d, vi, ei, params[k], now);
                        if (now != others[k]) { ++fails; std::printf("writing %s moved %s\n", p.id.c_str(), params[k].id.c_str()); }
                    }
                    // the disk may hold a value outside the documented range (it reads clamped); then restore the raw bytes
                    bool inRange = true;
                    { int u = rawField; using E = ParamDef::Enc;
                      if (p.enc == E::Off64) u -= 64; else if (p.enc == E::Off128) u -= 128;
                      else if (p.enc == E::Sm3) u = (u & 8) ? -(u & 7) : u; else if (p.enc == E::Sm4) u = (u & 16) ? -(u & 15) : u; else if (p.enc == E::Rev63) u = 63 - u; else if (p.enc == E::Off31) u -= 31;
                      inRange = u >= p.min && u <= p.max; }
                    if (inRange) {
                        setParam(d, vi, ei, p, before);
                        if (d.raw != snapshot) { ++fails; std::printf("restore failed %s\n", p.id.c_str()); }
                    } else {
                        ++outOfRange; d.raw = snapshot; d.reparseVoice(vi);
                    }
                    ++checks;
                }
            }
        }
        // multis: every part setting and multi effect setting, on all 16 multis
        for (int mi = 0; mi < 16; ++mi) {
            for (const auto& p : params) {
                if (!p.multi()) continue;
                int before = 0;
                if (!getParam(d, mi, 0, p, before)) { ++fails; std::printf("multi get failed %s\n", p.id.c_str()); continue; }
                const long at = paramByteIndex(d, mi, 0, p);
                std::vector<int> others(params.size(), -9999);
                for (size_t k = 0; k < params.size(); ++k) if (params[k].multi()) getParam(d, mi, 0, params[k], others[k]);
                const auto snapshot = d.raw;
                const int target = before == p.max ? p.min : before + 1;
                setParam(d, mi, 0, p, target);
                int after = 0; getParam(d, mi, 0, p, after);
                size_t diffs = 0; for (size_t i = 0; i < d.raw.size(); ++i) diffs += d.raw[i] != snapshot[i];
                const int mask = ((1 << p.bits) - 1) << p.shift;
                if (after != target || diffs != 1 || (d.raw[size_t(at)] & ~mask) != (snapshot[size_t(at)] & ~mask)) {
                    ++fails; std::printf("multi edit failed %s multi %d: wrote %d read %d, %zu bytes changed\n", p.id.c_str(), mi + 1, target, after, diffs);
                }
                for (size_t k = 0; k < params.size(); ++k) {
                    if (!params[k].multi() || &params[k] == &p) continue;
                    int now = -9999; getParam(d, mi, 0, params[k], now);
                    if (now != others[k]) { ++fails; std::printf("writing %s moved %s\n", p.id.c_str(), params[k].id.c_str()); }
                }
                // the decoded multi follows (parts: volume, tune, shift, outputs; effects: mode)
                const Multi& m = d.multis[size_t(mi)];
                if (p.scope == ParamDef::Scope::MultiPart) {
                    const MultiPart& mp = m.parts[p.op - 1];
                    const std::string f = p.id.substr(p.id.find_first_not_of("m0123456789"));
                    const int dv = f == "Vol" ? mp.volume : f == "Tune" ? mp.tune : f == "Shift" ? mp.noteShift : f == "Pan" ? mp.panRaw
                                 : f == "Out" ? (mp.out1 ? 1 : 0) | (mp.out2 ? 2 : 0) : -9999;
                    if (dv != -9999 && dv != target) { ++fails; std::printf("multi decoder disagrees on %s: %d vs %d\n", p.id.c_str(), dv, target); }
                }
                if (p.id == "mfxMode" && m.effects.mode != target) { ++fails; std::puts("multi effect mode not decoded"); }
                d.raw = snapshot; d.reparseMultis();
                ++checks;
            }
        }

        // save / reload / revert on the first FM voice
        int vi = -1; for (int i = 0; i < int(d.voices.size()); ++i) if (d.voices[size_t(i)].hasFM()) { vi = i; break; }
        int ei = 0; while (d.voices[size_t(vi)].elements[size_t(ei)].type != Element::Type::FM) ++ei;
        const ParamDef& cut = params[size_t(findParam("f1Cutoff"))];
        const ParamDef& ph = params[size_t(findParam("op3Phase"))];
        int c0, p0; getParam(d, vi, ei, cut, c0); getParam(d, vi, ei, ph, p0);
        setParam(d, vi, ei, cut, c0 == 64 ? 65 : 64);
        setParam(d, vi, ei, ph, p0 == 5 ? 6 : 5);
        if (!d.save("/tmp/evk_param_test.T0x", err)) { ++fails; std::printf("save failed: %s\n", err.c_str()); }
        DiskImage r; if (!DiskImage::load("/tmp/evk_param_test.T0x", r, err)) { ++fails; std::printf("reload failed\n"); }
        int c1, p1; getParam(r, vi, ei, cut, c1); getParam(r, vi, ei, ph, p1);
        if (c1 != (c0 == 64 ? 65 : 64) || p1 != (p0 == 5 ? 6 : 5) || r.raw != d.raw) { ++fails; std::puts("saved file doesn't match"); }
        setParam(r, vi, ei, cut, 10); r.revertVoice(vi);
        int c2; getParam(r, vi, ei, cut, c2);
        if (c2 != c1 || r.anyEdited()) { ++fails; std::puts("revert failed"); }
        std::remove("/tmp/evk_param_test.T0x");
    }
    std::printf("%d parameter checks (%d disk values outside the documented range, read clamped), %s\n",
                checks, outOfRange, fails ? "FAILURES" : "all editing tests passed");
    return fails ? 1 : 0;
}
