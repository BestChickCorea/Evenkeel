// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - SY77 voice bulk-dump SysEx, so edited voices can go back into a real SY77 (or another editor).
// Format: Yamaha "SY77 MIDI Data Format" 4.1 (voice bulk dump, tables 1-3 .. 1-9):
//   F0 43 0n 7A <byte count MSB, LSB> "LM  8101VC" 00 x14 <memory type> <memory number> <data> <checksum> F7
// The disk holds the same data in an internal packing; fields wider on the wire (algorithm sources, phase sync,
// wave numbers, EG/filter offsets) are split into 7-bit pieces. A port of an early investigation script (not kept), which was
// checked against another editor's blank voice; tools/syx_test checks this against that script's output.
#pragma once
#include "VoiceFileDisk.h"
#include <string>
#include <vector>

namespace evk {

// One voice as a bulk dump. `editBuffer` = send it to the SY77's edit buffer (memory type 7F) instead of
// internal memory slot `voiceIndex` (I01-I64). Returns false (with a reason) for empty or unusable slots.
bool voiceToSysEx(const DiskImage& disk, int voiceIndex, bool editBuffer, std::vector<uint8_t>& out, std::string& reason);

// Every usable voice on the disk, one dump after another (load it with a SysEx librarian to fill internal memory).
std::vector<uint8_t> allVoicesSysEx(const DiskImage& disk, int& written, int& skipped);

// A multi as the synth's bulk dump carries it ("LM  8101MU": the disk's 170-byte record as it is), into internal multi m
bool multiToSysEx(const DiskImage& disk, int m, std::vector<uint8_t>& out);
// The song memory as the synth's "Seq All" bulk dump carries it ("LM  KSEQ"): a disk file's sequencer part (from 0x10800,
// "COM-KSEQ..."), in the memory's layout (its header is 2 bytes shorter than the disk's), 512 bytes a block written as
// hex text, every block with its own count and checksum, all in one message. Empty when the disk has no sequencer part.
std::vector<uint8_t> songMemorySysEx(const DiskImage& disk);

// ---- import: the reverse, for voices sent from an SY77 (or a librarian) ----
struct ReceivedVoice {
    int slot = -1;                 // internal memory I01-I64 as 0-63; -1 = sent to the edit buffer
    std::vector<uint8_t> bytes;    // the voice in disk packing, sized for its slot (720 bytes for I01-I48, 1376 for I49-I64)
    std::string name;
};

// Decodes one voice bulk dump (F0 ... F7). `fill` (optional, the slot's current bytes) supplies the few disk bytes a
// dump doesn't carry; without it they are 0. Returns false with a reason (wrong format, bad checksum, too big for the slot).
bool sysExToVoice(const uint8_t* msg, size_t len, const uint8_t* fill, ReceivedVoice& out, std::string& reason);

// Every voice bulk dump in a byte stream (a .syx file, or what arrived over MIDI). Other messages are skipped;
// `problems` lists dumps that couldn't be read. An edit-buffer dump goes to `editBufferSlot` when that is 0-63.
std::vector<ReceivedVoice> parseVoiceDumps(const std::vector<uint8_t>& data, const DiskImage* fillFrom,
                                           std::vector<std::string>& problems, int editBufferSlot = -1);

// Puts received voices into a disk image's memory (its raw bytes), and re-reads them. Returns how many went in.
int storeVoices(DiskImage& disk, const std::vector<ReceivedVoice>& voices);
// Every multi bulk dump ("LM  8101MU", 170 bytes each) in a byte stream, stored into the disk's multi it names (1-16).
// Returns how many; `names` gets each one's slot and name.
int storeMultiDumps(DiskImage& disk, const std::vector<uint8_t>& data, std::vector<std::string>* names = nullptr);

} // namespace evk
