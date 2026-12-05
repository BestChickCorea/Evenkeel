// SPDX-License-Identifier: AGPL-3.0-or-later
#include "NoteFx.h"
#include <algorithm>
#include <cmath>

namespace evk {

namespace {
struct Scale { const char* name; int steps[12]; int n; };
const Scale kScales[] = {
    {"Off (chromatic)",  {0,1,2,3,4,5,6,7,8,9,10,11}, 12},
    {"Major",            {0,2,4,5,7,9,11}, 7},
    {"Natural minor",    {0,2,3,5,7,8,10}, 7},
    {"Harmonic minor",   {0,2,3,5,7,8,11}, 7},
    {"Melodic minor",    {0,2,3,5,7,9,11}, 7},
    {"Dorian",           {0,2,3,5,7,9,10}, 7},
    {"Phrygian",         {0,1,3,5,7,8,10}, 7},
    {"Lydian",           {0,2,4,6,7,9,11}, 7},
    {"Mixolydian",       {0,2,4,5,7,9,10}, 7},
    {"Locrian",          {0,1,3,5,6,8,10}, 7},
    {"Major pentatonic", {0,2,4,7,9}, 5},
    {"Minor pentatonic", {0,3,5,7,10}, 5},
    {"Blues",            {0,3,5,6,7,10}, 6},
    {"Whole tone",       {0,2,4,6,8,10}, 6},
};
const char* kModes[] = {"Up", "Down", "Up-down", "Down-up", "Random", "As played", "Chord"};
bool inScale(int type, int pc) {
    const Scale& s = kScales[type];
    for (int i = 0; i < s.n; ++i) if (s.steps[i] == pc) return true;
    return false;
}
}

int NoteFx::numScales() { return int(sizeof(kScales) / sizeof(kScales[0])); }
int NoteFx::scaleSteps(int t, int* out) {
    const Scale& s = kScales[(t >= 0 && t < numScales()) ? t : 0];
    for (int i = 0; i < s.n; ++i) out[i] = s.steps[i];
    return s.n;
}
const char* NoteFx::scaleName(int t) { return (t >= 0 && t < numScales()) ? kScales[t].name : "?"; }
int NoteFx::numArpModes() { return int(sizeof(kModes) / sizeof(kModes[0])); }
const char* NoteFx::arpModeName(int m) { return (m >= 0 && m < numArpModes()) ? kModes[m] : "?"; }

NoteFx::NoteFx() {
    for (int i = 0; i < 128; ++i) { physicalVel[i] = 0; mapped[i] = -1; outCount[i] = 0; }
    arpNotes.reserve(128); sounding.reserve(128);
}

void NoteFx::setSampleRate(double s) { sr = s > 0 ? s : 44100.0; }

void NoteFx::setScale(int root, int type) {
    scaleRoot = ((root % 12) + 12) % 12;
    scaleType = (type >= 0 && type < numScales()) ? type : 0;
}

void NoteFx::setArp(const ArpSettings& s) {
    ArpSettings c = s;
    c.octaves = std::clamp(c.octaves, 1, 4);
    c.gate = std::clamp(c.gate, 0.05f, 1.0f);
    c.mode = std::clamp(c.mode, 0, numArpModes() - 1);
    if (c.stepBeats <= 0) c.stepBeats = 0.25;
    if (c.enabled != arp.enabled || c.latch != arp.latch) { pendingArp = c; arpChanged = true; }
    else arp = c;
}

int NoteFx::quantize(int n) const {
    if (scaleType == 0) return n;
    for (int d = 0; d <= 6; ++d) {                 // nearest scale note; ties go down
        const int lo = n - d, hi = n + d;
        if (lo >= 0 && inScale(scaleType, ((lo - scaleRoot) % 12 + 12) % 12)) return lo;
        if (hi <= 127 && inScale(scaleType, ((hi - scaleRoot) % 12 + 12) % 12)) return hi;
    }
    return n;
}

void NoteFx::emitOn(int note, int vel, int pos, std::vector<NoteEvent>& out) {
    if (note < 0 || note > 127) return;
    ++outCount[note];
    out.push_back({pos, note, vel, true});
}

void NoteFx::emitOff(int note, int pos, std::vector<NoteEvent>& out) {
    if (note < 0 || note > 127 || outCount[note] <= 0) return;
    if (--outCount[note] == 0) out.push_back({pos, note, 0, false});
}

bool NoteFx::anyPhysicalHeld() const {
    for (int v : physicalVel) if (v > 0) return true;
    return false;
}

void NoteFx::rebuildArpListFromPhysical() {
    // keep the order notes were played; drop keys no longer down; add keys that are down
    std::vector<Held> keep;
    for (auto& h : arpNotes) if (physicalVel[h.note] > 0) keep.push_back(h);
    for (int n = 0; n < 128; ++n)
        if (physicalVel[n] > 0 && std::none_of(keep.begin(), keep.end(), [n](const Held& h) { return h.note == n; }))
            keep.push_back({n, physicalVel[n], ++orderCounter});
    arpNotes = keep;
}

void NoteFx::handleInput(const NoteEvent& e, int pos, std::vector<NoteEvent>& out) {
    if (e.note < 0 || e.note > 127) return;
    if (!arp.enabled) {
        if (e.on) {
            physicalVel[e.note] = std::max(1, e.velocity);
            if (mapped[e.note] >= 0) emitOff(mapped[e.note], pos, out);   // repeated note-on without off
            mapped[e.note] = quantize(e.note);
            emitOn(mapped[e.note], e.velocity, pos, out);
        } else {
            physicalVel[e.note] = 0;
            if (mapped[e.note] >= 0) { emitOff(mapped[e.note], pos, out); mapped[e.note] = -1; }
        }
        return;
    }
    // arpeggiator: track keys, the clock does the playing
    if (e.on) {
        if (arp.latch && !anyPhysicalHeld()) arpNotes.clear();           // a fresh chord replaces the latched one
        physicalVel[e.note] = std::max(1, e.velocity);
        arpNotes.erase(std::remove_if(arpNotes.begin(), arpNotes.end(), [&](const Held& h) { return h.note == e.note; }), arpNotes.end());
        arpNotes.push_back({e.note, std::max(1, e.velocity), ++orderCounter});
        if (!running) { running = true; toStep = 0; step = 0; lastRandom = -1; }
    } else {
        physicalVel[e.note] = 0;
        if (!arp.latch)
            arpNotes.erase(std::remove_if(arpNotes.begin(), arpNotes.end(), [&](const Held& h) { return h.note == e.note; }), arpNotes.end());
        if (arpNotes.empty()) arpStop(pos, out);
    }
}

void NoteFx::arpReleaseSounding(int pos, std::vector<NoteEvent>& out) {
    for (int n : sounding) emitOff(n, pos, out);
    sounding.clear();
    gateLeft = -1;
    gateArmed = false;
}

void NoteFx::arpStop(int pos, std::vector<NoteEvent>& out) {
    arpReleaseSounding(pos, out);
    running = false;
}

void NoteFx::arpStep(int pos, double stepSamples, std::vector<NoteEvent>& out) {
    arpReleaseSounding(pos, out);
    if (arpNotes.empty()) { running = false; return; }

    // base list: quantized notes, sorted by pitch (or by play order for "As played")
    std::vector<Held> base = arpNotes;
    if (arp.mode == AsPlayed)
        std::sort(base.begin(), base.end(), [](const Held& a, const Held& b) { return a.order < b.order; });
    else
        std::sort(base.begin(), base.end(), [](const Held& a, const Held& b) { return a.note < b.note; });
    for (auto& h : base) h.note = quantize(h.note);
    base.erase(std::unique(base.begin(), base.end(), [](const Held& a, const Held& b) { return a.note == b.note; }), base.end());

    std::vector<Held> seq;
    for (int o = 0; o < arp.octaves; ++o)
        for (auto& h : base) if (h.note + 12 * o <= 127) seq.push_back({h.note + 12 * o, h.velocity, h.order});
    const int n = int(seq.size());
    if (n == 0) { running = false; return; }

    if (arp.mode == Chord) {
        const int o = int(step % arp.octaves);
        for (auto& h : base) {
            const int note = h.note + 12 * o;
            if (note <= 127) { emitOn(note, h.velocity, pos, out); sounding.push_back(note); }
        }
    } else {
        int idx = 0;
        switch (arp.mode) {
            case Up: case AsPlayed: idx = int(step % n); break;
            case Down: idx = n - 1 - int(step % n); break;
            case UpDown: case DownUp: {
                const int period = n > 1 ? 2 * n - 2 : 1;
                int k = int(step % period);
                idx = k < n ? k : period - k;
                if (arp.mode == DownUp) idx = n - 1 - idx;
                break;
            }
            case Random: {
                rng = rng * 1664525u + 1013904223u;
                idx = int((rng >> 8) % uint32_t(n));
                if (n > 1 && idx == lastRandom) idx = (idx + 1) % n;
                lastRandom = idx;
                break;
            }
            default: break;
        }
        emitOn(seq[size_t(idx)].note, seq[size_t(idx)].velocity, pos, out);
        sounding.push_back(seq[size_t(idx)].note);
    }
    ++step;
    gateLeft = std::max(1.0, stepSamples * std::min(0.98, double(arp.gate)));
    gateArmed = true;
}

void NoteFx::process(const std::vector<NoteEvent>& in, int numSamples, double bpm, std::vector<NoteEvent>& out) {
    if (arpChanged) {                                   // switching the arp or latch on/off
        arpChanged = false;
        const bool wasOn = arp.enabled;
        arp = pendingArp;
        if (!wasOn && arp.enabled) {                    // pass-through notes stop; held keys feed the arp
            for (int i = 0; i < 128; ++i) if (mapped[i] >= 0) { emitOff(mapped[i], 0, out); mapped[i] = -1; }
            rebuildArpListFromPhysical();
            if (!arpNotes.empty() && !running) { running = true; toStep = 0; step = 0; }
        } else if (wasOn && !arp.enabled) {             // arp stops; keys still down sound normally
            arpStop(0, out);
            arpNotes.clear();
            for (int i = 0; i < 128; ++i)
                if (physicalVel[i] > 0) { mapped[i] = quantize(i); emitOn(mapped[i], physicalVel[i], 0, out); }
        } else if (arp.enabled && !arp.latch) {         // latch released: drop keys no longer held
            rebuildArpListFromPhysical();
            if (arpNotes.empty()) arpStop(0, out);
        }
    }

    const double stepSamples = std::max(1.0, arp.stepBeats * 60.0 / std::max(20.0, bpm) * sr);
    size_t i = 0;
    int pos = 0;
    for (;;) {
        while (i < in.size() && in[i].offset <= pos) handleInput(in[i++], pos, out);
        if (arp.enabled) {
            if (gateArmed && gateLeft <= 0.0) arpReleaseSounding(pos, out);   // (the count usually ends a fraction below zero)
            if (running && toStep <= 0.0) { arpStep(pos, stepSamples, out); toStep += stepSamples; }
        }
        if (pos >= numSamples) break;
        int next = i < in.size() ? std::min(in[i].offset, numSamples) : numSamples;
        if (arp.enabled && running) next = std::min(next, pos + std::max(1, int(std::ceil(toStep))));
        if (arp.enabled && gateArmed && gateLeft > 0) next = std::min(next, pos + std::max(1, int(std::ceil(gateLeft))));
        next = std::max(next, pos + 1);
        const int adv = next - pos;
        if (running) toStep -= adv;
        if (gateArmed) gateLeft -= adv;
        pos = next;
        if (pos >= numSamples && i >= in.size()) {
            // timers that land exactly on the block end fire at the start of the next block
            break;
        }
    }
}

void NoteFx::allNotesOff(std::vector<NoteEvent>& out) {
    for (int n = 0; n < 128; ++n) {
        if (outCount[n] > 0) out.push_back({0, n, 0, false});
        outCount[n] = 0; physicalVel[n] = 0; mapped[n] = -1;
    }
    arpNotes.clear(); sounding.clear();
    running = false; gateLeft = -1; gateArmed = false;
}

} // namespace evk
