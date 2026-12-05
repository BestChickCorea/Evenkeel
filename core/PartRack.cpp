// SPDX-License-Identifier: AGPL-3.0-or-later
#include "PartRack.h"
#include "EvenkeelBank.h"
#include <algorithm>
#include <cmath>

namespace evk {

PartRack::Status PartRack::statusFor(const Voice* v) const {
    if (!v) return Status::Unassigned;
    if (v->hasFM() || (bank && v->decoded)) return Status::Playable;
    return Status::SampleOnly;
}

void PartRack::setSampleRate(double s) {
    sr = s;
    for (auto& sy : synths) { sy.setSampleRate(s); sy.setChannelVolumeHandledOutside(true); }   // cc7 below
    for (auto& c : comps) c.prepare(s);
    cc7.fill(1.0f); cc11.fill(1.0f); act.fill(0.0f);
}

static float squaredLaw(int v) { const float x = std::clamp(v, 0, 127) / 127.0f; return x * x; }

void PartRack::assignFromMulti(const DiskImage& disk, const Multi& m) {
    static const char* where[] = {"internal", "card", "preset bank 1", "preset bank 2"};
    for (int c = 0; c < 16; ++c) {
        const MultiPart& mp = m.parts[c];
        Part p;
        p.volume = squaredLaw(mp.volume);
        p.noteShift = mp.noteShift;
        p.groups = (mp.out1 ? 1 : 0) | (mp.out2 ? 2 : 0);
        p.tuneCents = mp.tune * 1.171875f;
        p.staticPan = mp.panRaw == 0 ? -999 : std::clamp(mp.panRaw - 32, -31, 31);
        if (mp.memory == MultiPart::Internal && mp.voiceNumber >= 1 && mp.voiceNumber <= int(disk.voices.size())) {
            p.voiceIndex = mp.voiceNumber - 1;
            p.voice = &disk.voices[size_t(p.voiceIndex)];
            p.status = statusFor(p.voice);
            if (p.status == Status::SampleOnly) p.reason = "sample voice: no waves loaded";
        } else if (mp.memory == MultiPart::Card && card != nullptr && mp.voiceNumber >= 1 && mp.voiceNumber <= int(card->voices.size())) {
            const int n = mp.voiceNumber - 1;
            p.voiceIndex = 1300 + n;
            p.voice = &card->voices[size_t(n)];
            p.status = statusFor(p.voice);
            p.reason = "card voice " + std::string(1, char('A' + n / 16)) + std::to_string(n % 16 + 1) + " " + p.voice->name + ", from the card " + cardName;
        } else if ((mp.memory == MultiPart::Preset1 || mp.memory == MultiPart::Preset2)
                   && presets[mp.memory == MultiPart::Preset1 ? 0 : 1] != nullptr && mp.voiceNumber >= 1
                   && mp.voiceNumber <= int(presets[mp.memory == MultiPart::Preset1 ? 0 : 1]->voices.size())) {
            // the factory preset itself, from the synth's own dump
            const int bankNo = mp.memory == MultiPart::Preset1 ? 1 : 2;
            const int n = mp.voiceNumber - 1;
            p.voiceIndex = 1000 + 100 * bankNo + n;
            p.voice = &presets[size_t(bankNo - 1)]->voices[size_t(n)];
            p.status = statusFor(p.voice);
            p.reason = "preset P" + std::to_string(bankNo) + "-" + char('A' + n / 16) + std::to_string(n % 16 + 1) + " " + p.voice->name
                       + ", from your synth's dump";
        } else if ((mp.memory == MultiPart::Preset1 || mp.memory == MultiPart::Preset2) && standIn != nullptr
                   && standInFor(*standIn, mp.memory == MultiPart::Preset1 ? 1 : 2, mp.voiceNumber) >= 0) {
            // a factory preset: Evenkeel's voice of the same kind stands in
            const int bankNo = mp.memory == MultiPart::Preset1 ? 1 : 2;
            const int k = standInFor(*standIn, bankNo, mp.voiceNumber);
            p.voiceIndex = 1000 + k;
            p.voice = &standIn->voices[size_t(k)];
            p.status = statusFor(p.voice);
            const int n = mp.voiceNumber - 1;
            p.reason = "stand-in for preset P" + std::to_string(bankNo) + "-" + char('A' + n / 16) + std::to_string(n % 16 + 1) + " "
                       + bank::factoryPresetName(bankNo, mp.voiceNumber) + ": Evenkeel's " + p.voice->name;
        } else {
            p.status = Status::NotOnDisk;
            p.reason = std::string("uses ") + where[mp.memory & 3] + " voice " + std::to_string(mp.voiceNumber)
                       + (mp.memory == MultiPart::Card ? ": no voice card inserted (File > Cards)" : ", which isn't on the disk");
        }
        parts[size_t(c)] = p;
        synths[size_t(c)].setVoice(p.status == Status::Playable ? p.voice : nullptr);
        synths[size_t(c)].setPartTuning(p.tuneCents);
        synths[size_t(c)].setStaticPan(p.staticPan);
        synths[size_t(c)].setGroupOverride(p.groups);
    }
    cc7.fill(1.0f); cc11.fill(1.0f);
}

void PartRack::updateFromMulti(const Multi& m) {
    for (int c = 0; c < 16; ++c) {
        const MultiPart& mp = m.parts[c];
        Part& p = parts[size_t(c)];
        p.volume = squaredLaw(mp.volume);
        p.noteShift = mp.noteShift;
        p.groups = (mp.out1 ? 1 : 0) | (mp.out2 ? 2 : 0);
        p.tuneCents = mp.tune * 1.171875f;
        p.staticPan = mp.panRaw == 0 ? -999 : std::clamp(mp.panRaw - 32, -31, 31);
        synths[size_t(c)].setPartTuning(p.tuneCents);
        synths[size_t(c)].setStaticPan(p.staticPan);
        synths[size_t(c)].setGroupOverride(p.groups);    // now, so notes started before the next render use it
    }
}

int PartRack::whichPresetBank(const DiskImage& v) {
    for (int b = 1; b <= 2; ++b) {
        int same = 0;
        for (int k = 0; k < 64 && k < int(v.voices.size()); ++k) {
            std::string n = v.voices[size_t(k)].name;
            while (!n.empty() && n.back() == ' ') n.pop_back();
            same += n == bank::factoryPresetName(b, k + 1);
        }
        if (same >= 56) return b;
    }
    return 0;
}

int PartRack::standInFor(const DiskImage& b, int presetBank, int number) {
    const std::string want = bank::presetStandInName(presetBank, number);
    if (want.empty()) return -1;
    for (int k = 0; k < int(b.voices.size()); ++k) {
        std::string n = b.voices[size_t(k)].name;
        while (!n.empty() && n.back() == ' ') n.pop_back();
        if (n == want) return k;
    }
    return -1;
}

void PartRack::assignVoice(const DiskImage& disk, int c, int voiceIndex) {
    if (c < 0 || c > 15) return;
    Part& p = parts[size_t(c)];
    const int pb = voiceIndex >= 1100 && voiceIndex < 1300 ? (voiceIndex - 1000) / 100 : 0;    // 1100 + n P1, 1200 + n P2
    if (pb > 0 && presets[size_t(pb - 1)] != nullptr && voiceIndex % 100 < int(presets[size_t(pb - 1)]->voices.size())) {
        p.voiceIndex = voiceIndex;
        p.voice = &presets[size_t(pb - 1)]->voices[size_t(voiceIndex % 100)];
        p.status = statusFor(p.voice);
        p.reason = "preset P" + std::to_string(pb) + " " + p.voice->name + ", from your synth's dump";
    } else if (voiceIndex >= 1300 && voiceIndex < 1400 && card != nullptr && voiceIndex - 1300 < int(card->voices.size())) {
        p.voiceIndex = voiceIndex;
        p.voice = &card->voices[size_t(voiceIndex - 1300)];
        p.status = statusFor(p.voice);
        p.reason = "card voice " + p.voice->name + ", from the card " + cardName;
    } else if (voiceIndex >= 1000 && voiceIndex < 1100 && standIn != nullptr && voiceIndex - 1000 < int(standIn->voices.size())) {
        p.voiceIndex = voiceIndex;
        p.voice = &standIn->voices[size_t(voiceIndex - 1000)];
        p.status = statusFor(p.voice);
        p.reason = "Evenkeel's own " + p.voice->name;
    } else if (voiceIndex >= 0 && voiceIndex < int(disk.voices.size())) {
        p.voiceIndex = voiceIndex;
        p.voice = &disk.voices[size_t(voiceIndex)];
        p.status = statusFor(p.voice);
        p.reason = p.status == Status::SampleOnly ? "sample voice: no waves loaded" : "";
    } else {
        p.voiceIndex = -1; p.voice = nullptr; p.status = Status::Unassigned; p.reason = "no voice";
    }
    synths[size_t(c)].setVoice(p.status == Status::Playable ? p.voice : nullptr);
}

void PartRack::assignExternal(int c, const Voice* v, int voiceIndex, const std::string& reason) {
    if (c < 0 || c > 15) return;
    Part& p = parts[size_t(c)];
    if (v == nullptr) { p.voiceIndex = -1; p.voice = nullptr; p.status = Status::Unassigned; p.reason = "no voice"; }
    else { p.voiceIndex = voiceIndex; p.voice = v; p.status = statusFor(v); p.reason = reason; }
    synths[size_t(c)].setVoice(p.status == Status::Playable ? p.voice : nullptr);
}

void PartRack::allNotesOff() { for (auto& s : synths) s.allNotesOff(); }
void PartRack::allNotesOff(int c) { if (c >= 0 && c < 16) synths[size_t(c)].allNotesOff(); }

void PartRack::apply(const SeqEvent& e) {
    const size_t c = size_t(e.channel & 15);
    switch (e.kind) {
        case SeqEvent::NoteOn: {
            const int n = std::clamp(e.a + parts[c].noteShift, 0, 127);
            if (anyLocks(e.locks)) synths[c].setNextNoteLocks(e.locks);
            synths[c].noteOn(n, e.b);
            act[c] = 1.0f;
            break;
        }
        case SeqEvent::NoteOff: synths[c].noteOff(std::clamp(e.a + parts[c].noteShift, 0, 127)); break;
        case SeqEvent::Control:
            if (e.a == 7) cc7[c] = squaredLaw(e.b);
            else if (e.a == 11) cc11[c] = squaredLaw(e.b);
            synths[c].controller(e.a, e.b);   // wheels, pedals, sustain: routed by the voice's controller settings
            break;
        case SeqEvent::Bend: synths[c].pitchBend((e.b << 7) | e.a); break;
        case SeqEvent::Aftertouch: synths[c].channelPressure(e.a); break;
        case SeqEvent::AllOff: synths[c].allNotesOff(); break;
        default: break;
    }
}

void PartRack::renderSegment(float* const* bus, int n, int from) {
    if (n <= 0) return;
    if (int(temp.size()) < 256 * n) temp.resize(size_t(256 * n));     // every part's 16 channels (4 outputs, 12 sends)
    const bool sendsWanted = fxBus != nullptr;
    // first every part plays, into its own channels (so any part can key another's compressor)
    for (size_t c = 0; c < 16; ++c) {
        float* base = temp.data() + c * 16 * size_t(n);
        if (parts[c].status != Status::Playable) continue;
        std::fill(base, base + 16 * n, 0.0f);
        float* t[4] = {base, base + n, base + 2 * n, base + 3 * n};
        float* ns[12];                                    // the notes' own sends (the matrix's FX 1-6 send)
        for (int k = 0; k < 12; ++k) ns[k] = base + (4 + k) * n;
        synths[c].setGroupOverride(parts[c].groups);
        synths[c].setSendOut(sendsWanted ? ns : nullptr);
        synths[c].render(t, n);
        synths[c].setSendOut(nullptr);
        float* key = keys[c].data() + from;
        for (int i = 0; i < n; ++i) key[i] = 0.5f * (t[0][i] + t[1][i] + t[2][i] + t[3][i]);
        if (synths[c].unheard(0) != nullptr)                 // (a drum stem per sound: the key is still the whole kit)
            for (int k = 0; k < 4; ++k) { const float* u = synths[c].unheard(k); for (int i = 0; i < n; ++i) key[i] += 0.5f * u[i]; }
    }
    // then each part's compressor, and into the mix and the sends
    if (int(gainBuf.size()) < n) { gainBuf.resize(size_t(n)); ownL.resize(size_t(n)); ownR.resize(size_t(n)); }
    for (size_t c = 0; c < 16; ++c) {
        if (parts[c].status != Status::Playable) continue;
        float* base = temp.data() + c * 16 * size_t(n);
        float* t[4] = {base, base + n, base + 2 * n, base + 3 * n};
        float* ns[12];
        for (int k = 0; k < 12; ++k) ns[k] = base + (4 + k) * n;
        if (comp[c].on) {
            comps[c].set(comp[c].s);
            const int k = comp[c].key;
            if (k >= 0 && k < 16 && size_t(k) != c) comps[c].gains(keys[size_t(k)].data() + from, nullptr, gainBuf.data(), n);
            else {
                for (int i = 0; i < n; ++i) { ownL[size_t(i)] = t[0][i] + t[2][i]; ownR[size_t(i)] = t[1][i] + t[3][i]; }
                if (synths[c].unheard(0) != nullptr)         // (a drum stem per sound: it still hears the whole kit)
                    for (int i = 0; i < n; ++i) { ownL[size_t(i)] += synths[c].unheard(0)[i] + synths[c].unheard(2)[i];
                                                  ownR[size_t(i)] += synths[c].unheard(1)[i] + synths[c].unheard(3)[i]; }
                comps[c].gains(ownL.data(), ownR.data(), gainBuf.data(), n);
            }
            for (int ch = 0; ch < 16; ++ch)
                for (int i = 0; i < n; ++i) base[ch * n + i] *= gainBuf[size_t(i)];
            grMost[c] = std::max(grMost[c], comps[c].reduction());
        }
        const float g0 = 0.5f * parts[c].volume * cc7[c] * cc11[c];
        const float g = g0 * stemGain[c];
        const float dry = g * dryKeep[c] * stemDry;
        float pk = 0;
        for (int k = 0; k < 4; ++k)
            for (int i = 0; i < n; ++i) { bus[k][i] += t[k][i] * dry; pk = std::max(pk, std::fabs(t[k][i] * g0)); }
        if (pk > peak[c].load(std::memory_order_relaxed)) peak[c].store(pk, std::memory_order_relaxed);
        levelNow[c] = std::max(levelNow[c], pk);
        if (sendsWanted)
            for (int bb = 0; bb < 6; ++bb) {
                float* L = fxBus[2 * bb] + from; float* R = fxBus[2 * bb + 1] + from;
                const float sg = g * fxSend[size_t(bb)][size_t(c)];
                if (sg > 0.f)
                    for (int i = 0; i < n; ++i) { L[i] += (t[0][i] + t[2][i]) * sg; R[i] += (t[1][i] + t[3][i]) * sg; }
                for (int i = 0; i < n; ++i) { L[i] += ns[2 * bb][i] * g; R[i] += ns[2 * bb + 1][i] * g; }
            }
    }
}

void PartRack::render(const std::vector<SeqEvent>& events, float* out, int n) {
    if (int(monoTemp.size()) < 4 * n) monoTemp.resize(size_t(4 * n));
    std::fill(monoTemp.begin(), monoTemp.begin() + 4 * n, 0.0f);
    float* b[4] = {monoTemp.data(), monoTemp.data() + n, monoTemp.data() + 2 * n, monoTemp.data() + 3 * n};
    render(events, b, n);
    for (int i = 0; i < n; ++i) out[i] += 0.5f * (b[0][i] + b[1][i] + b[2][i] + b[3][i]);
}

void PartRack::render(const std::vector<SeqEvent>& events, float* const* bus, int n) {
    for (auto& k : keys) { if (int(k.size()) < n) k.resize(size_t(n)); std::fill(k.begin(), k.begin() + n, 0.0f); }
    grMost.fill(0.0f);
    int pos = 0;
    auto seg = [&](int from, int len) {
        float* b[4] = {bus[0] + from, bus[1] + from, bus[2] + from, bus[3] + from};
        renderSegment(b, len, from);
    };
    for (const auto& e : events) {
        const int t = std::clamp(e.offset, 0, n);
        if (t > pos) { seg(pos, t - pos); pos = t; }
        apply(e);
    }
    seg(pos, n - pos);
    for (size_t c = 0; c < 16; ++c) {
        compGr[c].store(comp[c].on ? grMost[c] : 0.0f, std::memory_order_relaxed);
        if (!comp[c].on) comps[c].reset();
    }
    const float decay = std::exp(-float(n) / float(sr * 0.15));   // activity lights fade over ~0.15 s
    for (auto& a : act) a *= decay;
}

std::array<float, 6> PartRack::meterLevelsForVoice(int voiceIndex) const {
    for (size_t c = 0; c < 16; ++c)
        if (parts[c].voiceIndex == voiceIndex && parts[c].status == Status::Playable) {
            auto m = synths[c].meterLevels();
            for (float v : m) if (v > 0) return m;
        }
    return {};
}

} // namespace evk

namespace evk {
void PartRack::clear() {
    allNotesOff();
    for (size_t i = 0; i < parts.size(); ++i) { parts[i] = Part{}; synths[i].setVoice(nullptr); }
}
}
