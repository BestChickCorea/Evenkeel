// SPDX-License-Identifier: AGPL-3.0-or-later
// route_test: does every setting actually change the sound?
// For each of the voice and multi parameters, finds voices (or multis) on the disks it applies to, plays a fixed
// performance that exercises everything a setting can depend on (three notes at low / middle / high pitch and soft /
// medium / hard velocity, then the mod wheels, breath, foot, aftertouch and pitch bend moving, a release, a legato
// note), renders it through the voice's own effects, changes the setting, renders again and compares.
// A setting whose change makes no difference on any voice it applies to is reported.
// usage: route_test DISK... [--verbose]
#include "../core/FmEngine.h"
#include "../core/Effects.h"
#include "../core/PartRack.h"
#include "../core/VoiceParams.h"
#include <cmath>
#include <cstdio>
#include <cctype>
#include <cstring>
#include <map>
#include <memory>
#include <set>

using namespace evk;
static constexpr int kSr = 32000, kBlock = 256;

struct Disk { std::string name; std::unique_ptr<DiskImage> d; };

// the performance; `drumKey` >= 0 plays that drum key instead of the chord
static std::vector<float> perform(const DiskImage& d, int k, int drumKey, const WaveBank* bank) {
    const Voice& v = d.voices[size_t(k)];
    FmSynth s; s.setSampleRate(kSr); s.setWaveBank(bank); s.setVoice(&v);
    EffectRack fx; fx.prepare(kSr, kBlock); fx.set(v.effects);
    const int total = int(2.6 * kSr);
    std::vector<float> out(size_t(total) * 2, 0.f), g(4 * kBlock), o(4 * kBlock);
    struct Ev { int at; int kind; int a, b; };   // 0 on, 1 off, 2 cc, 3 bend, 4 pressure
    std::vector<Ev> evs;
    auto at = [](double t) { return int(t * kSr); };
    if (drumKey >= 0) { evs = {{0, 0, 36 + drumKey, 100}, {at(0.4), 1, 36 + drumKey, 0}, {at(0.9), 0, 36 + drumKey, 40}, {at(1.3), 1, 36 + drumKey, 0}}; }
    else {
        evs = {{0, 0, 36, 40}, {0, 0, 60, 90}, {0, 0, 84, 127},
               {at(0.35), 2, 1, 100}, {at(0.35), 2, 13, 90}, {at(0.4), 2, 2, 110}, {at(0.45), 2, 4, 95}, {at(0.5), 4, 105, 0},
               {at(0.55), 3, 16383, 0}, {at(0.75), 3, 0, 0}, {at(0.9), 3, 8192, 0},
               {at(1.0), 2, 7, 60}, {at(1.05), 2, 11, 80},
               {at(1.1), 1, 36, 0}, {at(1.1), 1, 84, 0},
               {at(1.25), 0, 67, 100}, {at(1.3), 1, 60, 0},                       // legato step (portamento, mono)
               {at(1.6), 1, 67, 0}, {at(1.7), 0, 72, 64}, {at(2.0), 1, 72, 0}};   // a fresh note after a gap
    }
    size_t e = 0;
    for (int p = 0; p < total; p += kBlock) {
        const int n = std::min(kBlock, total - p);
        while (e < evs.size() && evs[e].at < p + n) {
            const auto& x = evs[e++];
            switch (x.kind) {
                case 0: s.noteOn(x.a, x.b); break;
                case 1: s.noteOff(x.a); break;
                case 2: s.controller(x.a, x.b); break;
                case 3: s.pitchBend(x.a); break;
                case 4: s.channelPressure(x.a); break;
            }
        }
        std::fill(g.begin(), g.end(), 0.f);
        float* bus[4] = {g.data(), g.data() + kBlock, g.data() + 2 * kBlock, g.data() + 3 * kBlock};
        s.render(bus, n);
        fx.process(bus, o.data(), o.data() + kBlock, o.data() + 2 * kBlock, o.data() + 3 * kBlock, n);
        for (int i = 0; i < n; ++i) {
            out[size_t(2 * (p + i))] = o[size_t(i)] + o[size_t(2 * kBlock + i)];
            out[size_t(2 * (p + i) + 1)] = o[size_t(kBlock + i)] + o[size_t(3 * kBlock + i)];
        }
    }
    return out;
}

// a multi: one note on each part's channel, through the multi's effects
static std::vector<float> performMulti(const DiskImage& d, int m, const WaveBank* bank) {
    PartRack rack; rack.setSampleRate(kSr); rack.setWaveBank(bank); rack.assignFromMulti(d, d.multis[size_t(m)]);
    int any = 0; while (any < int(d.voices.size()) && !(d.voices[size_t(any)].decoded && d.voices[size_t(any)].hasFM())) ++any;
    for (int c = 0; c < 16; ++c)                       // parts on card / preset voices: give them a voice so their settings can be heard
        if (rack.part(c).status != PartRack::Status::Playable) rack.assignVoice(d, c, any);
    EffectRack fx; fx.prepare(kSr, kBlock); fx.set(d.multis[size_t(m)].effects);
    const int total = int(1.6 * kSr);
    std::vector<float> out(size_t(total) * 2, 0.f), g(8 * kBlock), o(4 * kBlock);
    for (int p = 0; p < total; p += kBlock) {
        const int n = std::min(kBlock, total - p);
        std::vector<SeqEvent> ev;
        if (p == 0) for (int c = 0; c < 16; ++c) ev.push_back({0, c, SeqEvent::NoteOn, 48 + 2 * c, 100});
        if (p <= int(0.8 * kSr) && int(0.8 * kSr) < p + n) for (int c = 0; c < 16; ++c) ev.push_back({0, c, SeqEvent::NoteOff, 48 + 2 * c, 0});
        std::fill(g.begin(), g.end(), 0.f);
        float* bus[4] = {g.data(), g.data() + kBlock, g.data() + 2 * kBlock, g.data() + 3 * kBlock};
        rack.render(ev, bus, n);
        fx.process(bus, o.data(), o.data() + kBlock, o.data() + 2 * kBlock, o.data() + 3 * kBlock, n);
        for (int i = 0; i < n; ++i) {
            out[size_t(2 * (p + i))] = o[size_t(i)] + o[size_t(2 * kBlock + i)];
            out[size_t(2 * (p + i) + 1)] = o[size_t(kBlock + i)] + o[size_t(3 * kBlock + i)];
        }
    }
    return out;
}

// Some settings only matter when another one is active (a filter envelope's rates when the filter follows its
// envelope, a pitch envelope's rates when its levels differ, a fixed note in fixed mode). Switch those on first.
static void enable(DiskImage& d, int k, int e, const ParamDef& p) {
    auto set = [&](const std::string& id, int v) { const int i = findParam(id); if (i >= 0 && allParams()[size_t(i)].id != p.id) setParam(d, k, e, allParams()[size_t(i)], v); };
    const std::string& id = p.id;
    for (const std::string pre : {"f1", "f2", "sf1", "sf2"}) {
        if (id.rfind(pre, 0) != 0 || id.size() <= pre.size() || !std::isupper(static_cast<unsigned char>(id[pre.size()]))) continue;
        set(pre + "Type", 1); set(pre + "Control", 0); set(pre + "Cutoff", 70);
        set(pre + "Level0", -50); set(pre + "Level1", 50); set(pre + "Level2", -30); set(pre + "Level3", 30); set(pre + "Level4", -10);
        set(pre + "RelLevel1", 40); set(pre + "RelLevel2", -40);
        for (const char* r : {"Rate1", "Rate2", "Rate3", "Rate4", "Rel1", "Rel2"}) set(pre + r, 50);   // ~0.1 s a stage: all four within the passage
        // a break point only matters when the offsets on either side of it differ (equal offsets: a flat line, wherever
        // the points sit), so give them a slope for the break point settings
        if (id.find("Bp") != std::string::npos) { set(pre + "Off1", -60); set(pre + "Off2", 0); set(pre + "Off3", 60); set(pre + "Off4", -60); }
    }
    for (const std::string pre : {"peg", "sPeg"}) {
        if (id.rfind(pre, 0) != 0) continue;
        set(pre + "Range", 2); set(pre + "L0", -40); set(pre + "L1", 40); set(pre + "L2", -30); set(pre + "L3", 20); set(pre + "RL", -40);
        for (const char* r : {"R1", "R2", "R3", "RR"}) set(pre + r, 50);
    }
    if (id.size() > 4 && id.rfind("op", 0) == 0 && (id.find("RR2") != std::string::npos || id.find("RL2") != std::string::npos)) {
        const std::string o = id.substr(0, 3);
        set(o + "RL1", 45); set(o + "RR1", 45); set(o + "RL2", 0); set(o + "RR2", 30);
    }
    if (id == "sFixedNote") set("sFixed", 1);
    // controller routings: the controller is one the performance moves, the depth is full, and the operators /
    // sample respond to amplitude modulation (tremolo and EG bias work through that sensitivity)
    for (const std::string c : {"vPm", "vAm", "vFm", "vPanLfo", "vPanBias", "vCutoff", "vEgBias", "vVol"}) {
        if (id.rfind(c, 0) != 0) continue;
        set(c + "Src", 1); set(c + "Amt", c == "vVol" ? 0 : 127);
        for (int o = 1; o <= 6; ++o) set("op" + std::to_string(o) + "Ams", 7);
        set("sAms", 7);
        set("lfoAmd", 0);
    }
    if (id == "elMicro") set("vMicro", 2 + 54);               // 1/4 tone: impossible to miss
    if (id == "vMicro") for (int el = 0; el < 4; ++el) { const int i = findParam("elMicro"); if (paramByteIndex(d, k, el, allParams()[size_t(i)]) >= 0) setParam(d, k, el, allParams()[size_t(i)], 1); }
}

static double difference(const std::vector<float>& a, const std::vector<float>& b) {
    double num = 0, den = 1e-12;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) { const double x = double(a[i]) - b[i]; num += x * x; den += double(a[i]) * a[i]; }
    return num / den;
}

int main(int argc, char** argv) {
    std::vector<Disk> disks;
    bool verbose = false;
    std::string only;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--verbose")) { verbose = true; continue; }
        if (!std::strcmp(argv[i], "--only") && i + 1 < argc) { only = "," + std::string(argv[++i]) + ","; continue; }
        auto d = std::make_unique<DiskImage>(); std::string err;
        if (DiskImage::load(argv[i], *d, err)) disks.push_back({argv[i], std::move(d)});
    }
    const auto bank = WaveBank::standard();
    const auto& defs = allParams();
    // determinism: the same performance renders the same
    {
        auto& d = *disks[0].d;
        int k = 0; while (!d.voices[size_t(k)].decoded) ++k;
        if (difference(perform(d, k, -1, bank.get()), perform(d, k, -1, bank.get())) != 0) { std::puts("FAIL renders aren't repeatable; can't test routes"); return 1; }
    }
    int tested = 0, silent = 0, notApplicable = 0;
    std::map<std::string, std::vector<std::string>> byJob;
    for (size_t pi = 0; pi < defs.size(); ++pi) {
        const ParamDef& p = defs[pi];
        if (!only.empty() && only.find("," + p.id + ",") == std::string::npos) continue;
        bool applies = false, heard = false;
        int tries = 0;
        std::string where;
        for (auto& disk : disks) {
            auto& d = *disk.d;
            const int records = p.multi() ? int(d.multis.size()) : int(d.voices.size());
            for (int k = 0; k < records && !heard && tries < 24; ++k) {
                if (!p.multi() && !d.voices[size_t(k)].decoded) continue;
                const int elements = p.scope == ParamDef::Scope::DrumKey ? 61 : p.multi() ? 1 : 4;
                for (int e = 0; e < elements && !heard && tries < 24; ++e) {
                    if (paramByteIndex(d, k, e, p) < 0) continue;
                    if (!p.multi() && p.scope != ParamDef::Scope::Common && p.scope != ParamDef::Scope::DrumKey && e >= int(d.voices[size_t(k)].elements.size())) continue;
                    if (p.scope == ParamDef::Scope::DrumKey) { const auto& dk = d.voices[size_t(k)].drumKeys; if (size_t(e) >= dk.size() || (!dk[size_t(e)].out1 && !dk[size_t(e)].out2 && p.label.find("Output") == std::string::npos)) continue; }
                    int v0 = 0;
                    if (!p.multi()) enable(d, k, e, p);
                    if (!getParam(d, k, e, p, v0)) continue;
                    applies = true;
                    ++tries;
                    const int drum = p.scope == ParamDef::Scope::DrumKey ? e : -1;
                    const auto before = p.multi() ? performMulti(d, k, bank.get()) : perform(d, k, drum, bank.get());
                    const int mid = (p.min + p.max) / 2;
                    std::vector<int> cands { v0 - p.min < (p.max - p.min) / 2 ? p.max : p.min, mid, v0 + 1 <= p.max ? v0 + 1 : v0 - 1 };
                    if (p.show == ParamDef::Show::Controller || p.id.size() > 3 && p.id.compare(p.id.size() - 3, 3, "Src") == 0)
                        for (int c : {1, 13, 2, 4, 121, 0}) cands.push_back(c);         // the controllers the performance moves (and off)
                    for (int cand : cands) {
                        if (cand == v0 || heard) continue;
                        setParam(d, k, e, p, cand);
                        const auto after = p.multi() ? performMulti(d, k, bank.get()) : perform(d, k, drum, bank.get());
                        if (difference(before, after) > 1e-9) { heard = true; where = disk.name + " " + (p.multi() ? "multi " : "voice ") + std::to_string(k + 1); }
                        setParam(d, k, e, p, v0);
                    }
                    if (p.multi()) d.reparseMultis(); else d.revertVoice(k);
                }
            }
            if (heard) break;
        }
        if (!applies) { ++notApplicable; continue; }
        ++tested;
        // silent here for a reason (the performance can't make them matter, or they're checked by another test)
        static const std::map<std::string, std::string> expected = {
            {"op6AccKeep", "operator 6 comes first: there's nothing in the accumulator to keep"},
            {"dAlt", "needs two keys of the choke group (wm_test checks it)"},
            {"vPortaMode", "mono voices with a portamento time only (ctrl_test checks it)"},
        };
        const bool fxSpare = p.fx >= 0 && p.fxIndex >= 2;   // effect types with fewer parameters ignore the rest (greyed in the Edit tab)
        const bool modulatorOnly = p.id.size() == 7 && p.id.compare(3, 4, "Corr") == 0;   // correction only acts on carriers
        const bool lateRelease = p.id.size() == 6 && (p.id.compare(3, 3, "RR2") == 0 || p.id.compare(3, 3, "RL2") == 0);
        if (!heard && (expected.count(p.id) || fxSpare || modulatorOnly || lateRelease || p.id == "mrev1P2")) {
            if (verbose) std::printf("skip %-45s %s\n", p.name.c_str(), expected.count(p.id) ? expected.at(p.id).c_str() : "only matters for some types / operators");
            continue;
        }
        if (!heard) { ++silent; byJob[p.job].push_back(p.name + " [" + p.id + "]"); }
        else if (verbose) std::printf("ok   %-45s %s\n", p.name.c_str(), where.c_str());
    }
    for (auto& [job, list] : byJob) {
        std::printf("%s:\n", job.c_str());
        for (auto& s : list) std::printf("   no audible effect: %s\n", s.c_str());
    }
    std::printf("%d settings tested, %d with no audible effect on any voice they apply to, %d not used on these disks\n", tested, silent, notApplicable);
    return silent ? 1 : 0;
}
