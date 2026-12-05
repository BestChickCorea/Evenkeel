// SPDX-License-Identifier: AGPL-3.0-or-later
#include "VoiceJobs.h"
#include "EvenkeelBank.h"
#include <algorithm>
#include <cstring>
#include <vector>

namespace evk {
namespace {
constexpr size_t FM_SZ = 313, WM_SZ = 99, SW_SZ = 9, SW0 = 66;
constexpr int kDrum = 10;
const char* layoutOf(int m) {
    static const char* l[] = {"F", "FF", "FFFF", "F", "FF", "W", "WW", "WWWW", "FW", "FFWW"};
    return (m >= 0 && m < 10) ? l[m] : "";
}
size_t firstElement(int voiceIndex) { return voiceIndex < 48 ? 84 : 102; }
struct Kept { char kind; std::vector<uint8_t> data, sw; };
}

const char* voiceModeName(int m) {
    static const char* n[] = {"1FM mono", "2FM mono", "4FM mono", "1FM poly", "2FM poly", "1WM poly",
                              "2WM poly", "4WM poly", "1FM+1WM", "2FM+2WM", "drum set"};
    return (m >= 0 && m < kVoiceModes) ? n[m] : "unknown";
}
int voiceModeElements(int m) { return m == kDrum ? 0 : int(std::strlen(layoutOf(m))); }
std::string slotName(int k) { return k < 0 || k > 63 ? std::string("?") : std::string(1, char('A' + k / 16)) + std::to_string(k % 16 + 1); }
bool voiceModeFits(int m, int voiceIndex) { return m >= 0 && m < kVoiceModes && (voiceModeElements(m) < 4 || voiceIndex >= 48); }

bool changeVoiceMode(uint8_t* r, size_t size, int voiceIndex, int mode, std::string& why) {
    if (mode < 0 || mode >= kVoiceModes) { why = "There's no such mode."; return false; }
    if (!voiceModeFits(mode, voiceIndex)) {
        why = "Four elements only fit in voices D1-D16 (49-64), as in the original disk format. Copy the voice there first.";
        return false;
    }
    const int old = r[0];
    // what the voice has now, element by element
    std::vector<Kept> kept;
    if (old != kDrum) {
        size_t p = firstElement(voiceIndex);
        const char* lay = layoutOf(old);
        for (int i = 0; lay[i]; ++i) {
            const size_t n = lay[i] == 'F' ? FM_SZ : WM_SZ;
            if (p + n > size) break;
            Kept k; k.kind = lay[i];
            k.data.assign(r + p, r + p + n);
            k.sw.assign(r + SW0 + SW_SZ * i, r + SW0 + SW_SZ * (i + 1));
            kept.push_back(std::move(k));
            p += n;
        }
    }
    const uint8_t volume = r[63];
    std::fill(r + 66, r + size, 0);
    r[0] = uint8_t(mode);
    if (mode == kDrum) {
        bank::drumBody(r, size);
        r[63] = volume;
        return true;
    }
    if (old == kDrum) {                          // a drum set keeps other things at 40-62: start from fresh controllers
        bank::initControllers(r + 40);
        r[63] = volume;
    }
    // the new elements: keep each kind's elements in order, then fresh ones
    size_t p = firstElement(voiceIndex);
    const char* lay = layoutOf(mode);
    size_t usedF = 0, usedW = 0;
    for (int i = 0; lay[i]; ++i) {
        const char kind = lay[i];
        const Kept* k = nullptr;
        size_t seen = 0;
        for (const auto& c : kept)
            if (c.kind == kind && seen++ == (kind == 'F' ? usedF : usedW)) { k = &c; break; }
        (kind == 'F' ? usedF : usedW)++;
        uint8_t* sw = r + SW0 + SW_SZ * i;
        if (k != nullptr) {
            std::memcpy(r + p, k->data.data(), k->data.size());
            std::memcpy(sw, k->sw.data(), SW_SZ);
        } else {
            if (kind == 'F') bank::initFmElement(r + p); else bank::initWmElement(r + p);
            bank::initSwitch(sw);
        }
        p += kind == 'F' ? FM_SZ : WM_SZ;
    }
    return true;
}

bool initElement(uint8_t* r, size_t size, int voiceIndex, int element, bool withSwitches) {
    const int mode = r[0];
    if (mode == kDrum) return false;
    const char* lay = layoutOf(mode);
    if (element < 0 || element >= int(std::strlen(lay))) return false;
    size_t p = firstElement(voiceIndex);
    for (int i = 0; i < element; ++i) p += lay[i] == 'F' ? FM_SZ : WM_SZ;
    if (p + (lay[element] == 'F' ? FM_SZ : WM_SZ) > size) return false;
    if (lay[element] == 'F') bank::initFmElement(r + p); else bank::initWmElement(r + p);
    if (withSwitches) bank::initSwitch(r + SW0 + SW_SZ * element);
    return true;
}

bool copyVoiceRecord(const uint8_t* src, int srcIndex, uint8_t* dst, int dstIndex, std::string& why) {
    const size_t srcSize = srcIndex < 48 ? 720 : 1376, dstSize = dstIndex < 48 ? 720 : 1376;
    const int mode = src[0];
    if (!voiceModeFits(mode, dstIndex)) {
        why = "Four elements only fit in voices D1-D16 (49-64), as in the original disk format.";
        return false;
    }
    std::vector<uint8_t> out(dstSize, 0);
    std::memcpy(out.data(), src, 66);
    if (mode == kDrum || mode < 0 || mode >= kVoiceModes) {
        std::memcpy(out.data() + 66, src + 66, std::min(srcSize, dstSize) - 66);
    } else {
        const char* lay = layoutOf(mode);
        size_t ps = firstElement(srcIndex), pd = firstElement(dstIndex);
        for (int i = 0; lay[i]; ++i) {
            const size_t n = lay[i] == 'F' ? FM_SZ : WM_SZ;
            if (ps + n > srcSize || pd + n > dstSize) break;
            std::memcpy(out.data() + SW0 + SW_SZ * i, src + SW0 + SW_SZ * i, SW_SZ);
            std::memcpy(out.data() + pd, src + ps, n);
            ps += n; pd += n;
        }
    }
    std::memcpy(dst, out.data(), dstSize);
    return true;
}

char elementKind(const uint8_t* r, int element) {
    const int mode = r[0];
    if (mode == kDrum || mode < 0 || mode >= kVoiceModes) return 0;
    const char* lay = layoutOf(mode);
    return element >= 0 && element < int(std::strlen(lay)) ? lay[element] : 0;
}

namespace {
bool elementSpan(const uint8_t* r, size_t size, int layout, int element, size_t& at, size_t& n) {
    const char kind = elementKind(r, element);
    if (!kind) return false;
    const char* lay = layoutOf(r[0]);
    at = firstElement(layout);
    for (int i = 0; i < element; ++i) at += lay[i] == 'F' ? FM_SZ : WM_SZ;
    n = kind == 'F' ? FM_SZ : WM_SZ;
    return at + n <= size;
}
}

bool copyElement(const uint8_t* src, size_t srcSize, int srcLayout, int srcElement,
                 uint8_t* dst, size_t dstSize, int dstLayout, int dstElement, bool withSwitches, std::string& why) {
    const char a = elementKind(src, srcElement), b = elementKind(dst, dstElement);
    if (!a) { why = "The source voice has no such element."; return false; }
    if (!b) { why = "This voice has no such element."; return false; }
    if (a != b) {
        why = std::string("An ") + (a == 'F' ? "FM" : "sample") + " element can only replace an " + (a == 'F' ? "FM" : "sample")
            + " element: element " + std::to_string(dstElement + 1) + " here is " + (b == 'F' ? "FM." : "a sample element.");
        return false;
    }
    size_t sa, sn, da, dn;
    if (!elementSpan(src, srcSize, srcLayout, srcElement, sa, sn) || !elementSpan(dst, dstSize, dstLayout, dstElement, da, dn)) {
        why = "The element doesn't fit the record.";
        return false;
    }
    std::vector<uint8_t> tmp(src + sa, src + sa + sn);      // (the same voice may be both source and destination)
    std::memcpy(dst + da, tmp.data(), dn);
    if (withSwitches) std::memmove(dst + SW0 + SW_SZ * dstElement, src + SW0 + SW_SZ * srcElement, SW_SZ);
    return true;
}

} // namespace evk
