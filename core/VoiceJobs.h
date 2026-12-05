// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the SY77's voice jobs that change a voice's structure: choosing its Mode (how many FM and sample elements
// it has, or a drum set) and initialising an element. Both work on a voice record in SY77 disk packing.
//
// The SY77's 11 modes: 1FM mono, 2FM mono, 4FM mono, 1FM poly, 2FM poly, 1WM poly, 2WM poly, 4WM poly,
// 1FM+1WM, 2FM+2WM, drum set. The four-element modes only fit in bank D (voices 49-64, the larger records): the
// SY77 stores them there only, and so do the disks.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace evk {

constexpr int kVoiceModes = 11;
const char* voiceModeName(int mode);             // "1FM mono" ... "drum set"
int voiceModeElements(int mode);                 // 1, 2 or 4 (0 for a drum set)
bool voiceModeFits(int mode, int voiceIndex);    // false: a four-element mode outside D1-D16
std::string slotName(int voiceIndex);            // 0 -> "A1", 63 -> "D16"

// Rewrites the voice record (`size` bytes, voice `voiceIndex` 0-63) for `mode`. The voice's name, effects and
// controllers stay. Elements stay where the new mode has a place of their kind, in order (the first FM element stays
// the first FM element, and so on), with their key, velocity, level and pan settings; places with nothing to keep get
// a fresh element (FM: one sine carrier; sample: wave 1). Changing to a drum set gives the Evenkeel Drum Kit's keys;
// changing from one gives fresh elements. False (record unchanged) when the mode doesn't fit the slot.
bool changeVoiceMode(uint8_t* record, size_t size, int voiceIndex, int mode, std::string& why);

// Initialises element `element` (0-based) of the voice: its data as a fresh element of its kind. Its switch block (key
// and velocity range, level, detune, pan) stays unless `withSwitches`.
bool initElement(uint8_t* record, size_t size, int voiceIndex, int element, bool withSwitches);

// Copies a voice record into another voice slot (the SY77's Store to another memory). Banks A-C and D lay the
// elements out differently (2 or 4 switch blocks before them), so the record is re-packed. False when a four-element
// voice would go to A-C.
bool copyVoiceRecord(const uint8_t* src, int srcIndex, uint8_t* dst, int dstIndex, std::string& why);

// Copies element `srcElement` of one voice record over element `dstElement` of another (or the same) voice, as the
// SY77's element copy does: all of its data, and with `withSwitches` its key and velocity range, level, detune and pan
// too. Both must be of the same kind (FM or sample). The layouts are the slots whose packing each record has
// (DiskImage::layoutSlot). False with a reason otherwise.
bool copyElement(const uint8_t* src, size_t srcSize, int srcLayout, int srcElement,
                 uint8_t* dst, size_t dstSize, int dstLayout, int dstElement, bool withSwitches, std::string& why);
// The kind of a voice's element: 'F' (FM), 'W' (sample), or 0 (no such element).
char elementKind(const uint8_t* record, int element);

} // namespace evk
