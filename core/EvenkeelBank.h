// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - Evenkeel's own internal bank: 64 voices and 16 multis, made here in code (nothing is copied from any
// disk). It is what New song plays when you haven't chosen a bank of your own, the way an SY77 plays its Internal
// memory. The voices use the SY77's own data format and real SY77 algorithms (their wiring bytes as the SY77 writes
// them), so the bank can be saved as a disk or sent to an SY77 as SysEx like any other.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace evk::bank {

constexpr const char* kVersion = "1.7";           // change when the voices change (the app then rewrites its copy)

// A complete SY77 "Synth All" disk image (.J01): system settings, 64 voices, 16 multis, no song.
std::vector<uint8_t> make();

// Fresh elements in SY77 disk packing, for changing a voice's mode or initialising an element: an FM element with one
// sine carrier (313 bytes), a sample element playing wave 1 (99 bytes), an element's switch block (9 bytes: level 127,
// the whole keyboard and velocity range), voice common controllers (26 bytes at byte 40), and a drum set's common
// bytes 40-62 plus its 61 keys (the Evenkeel Drum Kit) into a voice record of `size` bytes.
void initFmElement(uint8_t* element);
void initWmElement(uint8_t* element);
void initSwitch(uint8_t* block);
void initControllers(uint8_t* common40);
void drumBody(uint8_t* voice, size_t size);

// The SY77's two factory preset banks (P1, P2: 64 voices each, A1-D16), by name, and which of this bank's voices stands
// in for each (the same kind of instrument: GrandPiano -> Grand Pno, Wood Bass -> Acous Bass, Drum 1 -> Drum Kit ...),
// for multis and songs that use preset voices. bank 1 or 2, number 1-64; "" outside.
std::string factoryPresetName(int bank, int number);
std::string presetStandInName(int bank, int number);

} // namespace evk::bank
