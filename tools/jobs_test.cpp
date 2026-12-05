// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks the voice Mode and element Initialize jobs on every voice of the given disks: each voice changed to every
// mode its slot can hold decodes with the right elements, keeps its own elements in order (byte for byte), sounds,
// and changing back gives the original elements; four-element modes are refused outside D1-D16.
// usage: jobs_test DISK...
#include "../core/VoiceJobs.h"
#include "../core/VoiceFileDisk.h"
#include "../core/FmEngine.h"
#include "../core/WmWaves.h"
#include "../core/SysEx.h"
#include <cstdio>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using namespace evk;

static int fails = 0, checks = 0, keptSilent = 0;
static void check(bool ok, const std::string& what) { ++checks; if (!ok) { if (++fails < 400) std::printf("FAIL  %s\n", what.c_str()); } }

static float peakOf(const Voice& v, const WaveBank* b) {
    FmSynth s; s.setSampleRate(44100); s.setWaveBank(b); s.setVoice(&v);
    std::vector<float> g(4 * 256); float pk = 0;
    for (int note : {38, 48, 60, 72, 84})       // a few keys and velocities: an element may be zoned
        for (int vel : {40, 100, 127}) {
            s.allNotesOff(); s.noteOn(note, vel);
            for (int blk = 0; blk < 20; ++blk) {
                std::fill(g.begin(), g.end(), 0.f);
                float* bus[4] = {g.data(), g.data() + 256, g.data() + 512, g.data() + 768};
                s.render(bus, 256);
                for (float x : g) pk = std::max(pk, std::fabs(x));
            }
        }
    return pk;
}

int main(int argc, char** argv) {
    auto waves = WaveBank::standard();
    int voices = 0;
    for (int f = 1; f < argc; ++f) {
        DiskImage d; std::string err;
        if (!DiskImage::load(argv[f], d, err)) continue;
        for (int k = 0; k < int(d.voices.size()); ++k) {
            const Voice orig = d.voices[(size_t) k];
            if (!orig.decoded) continue;
            ++voices;
            const size_t at = DiskImage::voiceOffset(k), size = DiskImage::voiceSize(k);
            const std::vector<uint8_t> before(d.raw.begin() + (long) at, d.raw.begin() + (long) (at + size));
            for (int m = 0; m < kVoiceModes; ++m) {
                std::string why;
                const bool ok = changeVoiceMode(d.raw.data() + at, size, k, m, why);
                const std::string id = std::string(argv[f]).substr(std::string(argv[f]).find_last_of('/') + 1) + " " + std::to_string(k + 1) + " " + orig.name + " -> " + voiceModeName(m);
                if (!voiceModeFits(m, k)) { check(!ok && std::equal(before.begin(), before.end(), d.raw.begin() + (long) at), id + ": refused, unchanged"); continue; }
                check(ok, id + ": changes");
                d.reparseVoice(k);
                const Voice& v = d.voices[(size_t) k];
                check(v.decoded && v.mode == m, id + ": decodes as the new mode");
                check(m == 10 ? v.isDrumSet && v.drumKeys.size() == 61 : int(v.elements.size()) == voiceModeElements(m), id + ": has its elements");
                // its own elements stay, in order of their kind
                if (!orig.isDrumSet && m != 10) {
                    size_t nf = 0, nw = 0;
                    for (const auto& e : v.elements) {
                        const bool fm = e.type == Element::Type::FM;
                        size_t idx = fm ? nf++ : nw++, seen = 0;
                        for (const auto& o : orig.elements)
                            if ((o.type == Element::Type::FM) == fm && seen++ == idx) {
                                const size_t n = fm ? 313 : 99;
                                const bool same = std::memcmp(d.raw.data() + at + (size_t) e.blockOffset, before.data() + (size_t) o.blockOffset, n) == 0
                                               && std::memcmp(d.raw.data() + at + (size_t) e.switchOffset, before.data() + (size_t) o.switchOffset, 9) == 0;
                                check(same, id + ": keeps its own element");
                                break;
                            }
                    }
                }
                // a fresh element always sounds; a kept one may not on its own (e.g. a sample element that only
                // feeds the FM element, or one with its output off), so only a voice with something fresh must sound
                const int keptCount = orig.isDrumSet || m == 10 ? 0 : std::min<int>(int(orig.elements.size()), voiceModeElements(m));
                (void) keptCount;
                bool fresh = m == 10;
                if (!fresh) {
                    size_t ofm = 0, oaw = 0, nfm = 0, naw = 0;
                    for (auto& e : orig.elements) (e.type == Element::Type::FM ? ofm : oaw)++;
                    for (auto& e : v.elements) (e.type == Element::Type::FM ? nfm : naw)++;
                    fresh = nfm > ofm || naw > oaw || orig.isDrumSet;
                }
                const float pk = peakOf(v, waves.get());
                if (fresh) check(pk > 1e-4f, id + ": sounds");
                else if (pk <= 1e-4f) ++keptSilent;
                // and back to the original mode: the original elements, byte for byte
                changeVoiceMode(d.raw.data() + at, size, k, orig.mode, why);
                d.reparseVoice(k);
                if (!orig.isDrumSet && m != 10 && m != 5 && m != 6 && m != 7 && orig.mode != 10) {
                    bool same = true;
                    for (size_t e = 0; e < orig.elements.size(); ++e) {
                        const auto& o = orig.elements[e];
                        const size_t n = o.type == Element::Type::FM ? 313 : 99;
                        // kept only when the round trip kept that kind and count
                        const int want = o.type == Element::Type::FM ? std::max(0, voiceModeElements(m) - (m == 8 ? 1 : m == 9 ? 2 : 0)) : (m == 8 ? 1 : m == 9 ? 2 : 0);
                        size_t rank = 0; for (size_t j = 0; j < e; ++j) rank += orig.elements[j].type == o.type;
                        if ((int) rank >= want) continue;
                        same &= std::memcmp(d.raw.data() + at + (size_t) o.blockOffset, before.data() + (size_t) o.blockOffset, n) == 0;
                    }
                    check(same, id + " and back: its elements are unchanged");
                }
                std::copy(before.begin(), before.end(), d.raw.begin() + (long) at);
                d.reparseVoice(k);
            }
            // copy to a slot of the other size and back: decodes the same, elements byte for byte
            {
                const int other = k < 48 ? 48 + (k % 16) : k % 48;
                const size_t oat = DiskImage::voiceOffset(other), osize = DiskImage::voiceSize(other);
                const std::vector<uint8_t> keep(d.raw.begin() + (long) oat, d.raw.begin() + (long) (oat + osize));
                std::string why;
                const bool ok = copyVoiceRecord(before.data(), k, d.raw.data() + oat, other, why);
                if (!voiceModeFits(orig.mode, other)) check(!ok, orig.name + ": a four-element voice is refused in A-C");
                else {
                    check(ok, orig.name + ": copies to slot " + std::to_string(other + 1));
                    d.reparseVoice(other);
                    const Voice& c = d.voices[(size_t) other];
                    bool same = c.decoded && c.mode == orig.mode && c.name == orig.name && c.elements.size() == orig.elements.size();
                    for (size_t e = 0; same && e < orig.elements.size(); ++e) {
                        const size_t n = orig.elements[e].type == Element::Type::FM ? 313 : 99;
                        same = std::memcmp(d.raw.data() + oat + (size_t) c.elements[e].blockOffset, before.data() + (size_t) orig.elements[e].blockOffset, n) == 0
                            && std::memcmp(d.raw.data() + oat + (size_t) c.elements[e].switchOffset, before.data() + (size_t) orig.elements[e].switchOffset, 9) == 0;
                    }
                    if (orig.isDrumSet) same = c.isDrumSet && std::memcmp(d.raw.data() + oat + 66, before.data() + 66, 61 * 7) == 0;
                    check(same, orig.name + ": the copy in slot " + std::to_string(other + 1) + " is the same voice");
                }
                std::copy(keep.begin(), keep.end(), d.raw.begin() + (long) oat);
                d.reparseVoice(other);
            }
            // initialise each element: a fresh element of its kind that sounds; the switch block stays
            for (size_t e = 0; e < orig.elements.size(); ++e) {
                const auto& o = orig.elements[e];
                check(initElement(d.raw.data() + at, size, k, (int) e, false), "initialise element " + std::to_string(e + 1) + " of " + orig.name);
                check(std::memcmp(d.raw.data() + at + (size_t) o.switchOffset, before.data() + (size_t) o.switchOffset, 9) == 0, "initialise keeps the switch block");
                d.reparseVoice(k);
                const Voice& v = d.voices[(size_t) k];
                check(v.elements.size() == orig.elements.size() && v.elements[e].type == o.type, "initialise keeps the element's kind");
                std::copy(before.begin(), before.end(), d.raw.begin() + (long) at);
                d.reparseVoice(k);
            }
        }
    }
    // ---- element copy: every element of every voice onto an element of the same kind in another voice ----
    if (argc > 1) {
        DiskImage d; std::string err;
        if (DiskImage::load(argv[1], d, err)) {
            int copies = 0;
            for (int s = 0; s < 64; ++s)
                for (int t = 0; t < 64; t += 7) {
                    const Voice& sv = d.voices[(size_t) s];
                    const Voice tv = d.voices[(size_t) t];
                    if (!sv.decoded || !tv.decoded || sv.isDrumSet || tv.isDrumSet) continue;
                    const size_t ta = d.recordOffset(t), tn = d.recordSize(t);
                    const std::vector<uint8_t> keep(d.raw.begin() + (long) ta, d.raw.begin() + (long) (ta + tn));
                    const std::vector<uint8_t> src(d.raw.begin() + (long) d.recordOffset(s), d.raw.begin() + (long) (d.recordOffset(s) + d.recordSize(s)));
                    for (size_t se = 0; se < sv.elements.size(); ++se)
                        for (size_t te = 0; te < tv.elements.size(); ++te) {
                            std::string why;
                            const bool same = sv.elements[se].type == tv.elements[te].type;
                            const bool ok = copyElement(src.data(), src.size(), d.layoutSlot(s), (int) se, d.raw.data() + ta, tn, d.layoutSlot(t), (int) te, true, why);
                            if (!same) { check(!ok && !why.empty(), "copying an element onto one of the other kind is refused"); continue; }
                            check(ok, "copy " + sv.name + " element " + std::to_string(se + 1) + " to " + tv.name + " element " + std::to_string(te + 1));
                            d.reparseVoice(t);
                            const Voice& nv = d.voices[(size_t) t];
                            const size_t n = sv.elements[se].type == Element::Type::FM ? 313 : 99;
                            check(nv.elements.size() == tv.elements.size()
                                  && std::memcmp(d.raw.data() + ta + (size_t) nv.elements[te].blockOffset, src.data() + (size_t) sv.elements[se].blockOffset, n) == 0
                                  && std::memcmp(d.raw.data() + ta + (size_t) nv.elements[te].switchOffset, src.data() + (size_t) sv.elements[se].switchOffset, 9) == 0,
                                  "the copied element is the source element, byte for byte");
                            // the voice's other elements are untouched
                            for (size_t o = 0; o < tv.elements.size(); ++o)
                                if (o != te) check(std::memcmp(d.raw.data() + ta + (size_t) tv.elements[o].blockOffset, keep.data() + (size_t) tv.elements[o].blockOffset,
                                                               tv.elements[o].type == Element::Type::FM ? 313 : 99) == 0, "the other elements stay");
                            ++copies;
                            std::copy(keep.begin(), keep.end(), d.raw.begin() + (long) ta);
                            d.reparseVoice(t);
                        }
                }
            std::printf("%d element copies checked\n", copies);
        }
    }
    // ---- beyond the SY77: a voice in A-C with four elements (a full-size record past the file data) ----
    if (argc > 1) {
        DiskImage d; std::string err;
        if (DiskImage::load(argv[1], d, err)) {
            int k = -1;
            for (int i = 0; i < 48 && k < 0; ++i) if (d.voices[(size_t) i].mode == 8) k = i;   // 1FM+1WM
            if (k >= 0) {
                const Voice orig = d.voices[(size_t) k];
                const size_t fileSize = d.raw.size();
                d.widenVoice(k);
                check(d.isWide(k) && d.voices[(size_t) k].elements.size() == orig.elements.size() && d.voices[(size_t) k].name == orig.name,
                      "a widened voice is the same voice");
                std::string why;
                check(changeVoiceMode(d.raw.data() + d.recordOffset(k), d.recordSize(k), d.layoutSlot(k), 9, why), "2FM+2WM in a widened A-C voice");
                d.reparseVoice(k);
                const Voice& w = d.voices[(size_t) k];
                check(w.elements.size() == 4 && peakOf(w, waves.get()) > 1e-4f, "the four-element A-C voice plays");
                // as an SY77 slot holds it: two elements (one of each kind), and the file keeps its size
                const auto rec = d.hwRecord(k);
                check(rec.size() == DiskImage::voiceSize(k) && rec[0] == 8, "for the SY77 it is cut to 1FM+1WM");
                const std::string tmp = "/tmp/evk_wide_test.T01";
                check(d.save(tmp, err), "saves");
                DiskImage back;
                check(DiskImage::load(tmp, back, err) && back.raw.size() == fileSize, "the saved file is a normal SY77 file");
                check(back.voices[(size_t) k].decoded && back.voices[(size_t) k].mode == 8 && back.voices[(size_t) k].elements.size() == 2,
                      "and the slot holds a two-element voice");
                std::remove(tmp.c_str());
                std::vector<uint8_t> syx;
                check(voiceToSysEx(d, k, false, syx, why) && !syx.empty(), "a wide voice exports as SysEx");
                std::vector<std::string> problems;
                const auto in = parseVoiceDumps(syx, nullptr, problems);
                check(in.size() == 1 && in[0].bytes.size() == DiskImage::voiceSize(k) && in[0].bytes[0] == 8, "as its two-element SY77 form");
                d.dropWide();
                check(!d.isWide(k) && d.raw.size() == fileSize && d.voices[(size_t) k].mode == orig.mode, "dropping the wide records restores the file's own");
            }
        }
    }
    std::printf("(%d cut-down voices keep only elements that are silent on their own: fine)\n", keptSilent);
    std::printf("%d voices, %d checks\n%s\n", voices, checks, fails ? "FAILURES" : "all voice job tests passed");
    return fails ? 1 : 0;
}
