// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - every editable setting of a voice, mapped to its exact bits in the voice record (1:1 with the SY77).
// Edits are written straight into DiskImage::raw, so saving reproduces the original file except for what changed.
// Organised like the SY77's edit jobs (Voice common, FM element jobs 1-8), with plain-language names.
#pragma once
#include "VoiceFileDisk.h"
#include <string>
#include <vector>

namespace evk {

struct ParamDef {
    // FM element data / one FM operator / element level block (any element) / voice common / sample element data /
    // one drum key (the "element" index selects the key, 0 = C1) / a multi's common data (its effects) / one multi
    // part (op = part 1-16). For the two multi scopes, the "voice" index passed to get/set is the multi number (0-15).
    enum class Scope { Element, Operator, Switch, Common, Sample, DrumKey, MultiCommon, MultiPart };
    enum class Enc { U, Off64, Off128, Sm3, Sm4, Rev63, Off31 };     // plain, value+64, value+128, sign-magnitude (sign bit 3 or 4), 63-value
    enum class Show { Plain, LfoHz, SubLfoHz, DelaySec, CutoffHz, Coarse, FinePct, Detune, Signed, Choice, Note, Phase127, Phase99, Hold, Controller, MultiPan,
                      PanMemory, FxParam, Percent };
    std::string id;             // stable id (automation, saved projects, MIDI learn)
    std::string name;           // full name, spoken by screen readers ("Operator 3 envelope rate 2")
    std::string label;          // short on-screen label within its section ("Rate 2")
    std::string group;          // Voice-tab card for the core controls ("" = Edit tab only)
    std::string job;            // Edit-tab page, in SY77 job order
    std::string section;        // heading within the page
    Scope scope = Scope::Element;
    int op = 0;                 // operator number 1-6 for Scope::Operator
    int fx = -1, fxIndex = 0;   // effect parameters: unit 0 mod 1, 1 mod 2, 2 reverb 1, 3 reverb 2; parameter 0-3
    int offset = 0;             // byte within the element block / operator block / switch block / voice record
    int shift = 0, bits = 8;    // bit field within the byte
    Enc enc = Enc::U;
    int min = 0, max = 127;
    Show show = Show::Plain;
    std::vector<std::string> choices;   // for Show::Choice (index = value - min)
    bool core() const { return !group.empty(); }
    bool perOperator() const { return scope == Scope::Operator; }
    bool multi() const { return scope == Scope::MultiCommon || scope == Scope::MultiPart; }
};

// All parameters, in display order. Built once. The first ones (group set) are the Voice-tab "core" controls.
const std::vector<ParamDef>& allParams();
const std::vector<ParamDef>& coreParams();      // same objects' indices as allParams() for the core subset (kept for older code)
int findParam(const std::string& id);           // index into allParams()
std::vector<std::string> editJobs();            // job names in order

// Read / write one parameter of element `elementIndex` of voice `voiceIndex`. Returns false if not applicable
// (e.g. the element is a sample element). set() re-decodes the voice afterwards.
bool getParam(const DiskImage& d, int voiceIndex, int elementIndex, const ParamDef& p, int& value);
bool setParam(DiskImage& d, int voiceIndex, int elementIndex, const ParamDef& p, int value);
bool getOriginalParam(const DiskImage& d, int voiceIndex, int elementIndex, const ParamDef& p, int& value);
long paramByteIndex(const DiskImage& d, int voiceIndex, int elementIndex, const ParamDef& p);   // -1 if n/a

// Human-readable value, in real units where known ("4.6 Hz", "2.4 kHz", "x2", "C3").
std::string formatParam(const ParamDef& p, int value);
// Coarse / Fine read differently when the operator is in fixed-frequency mode (Hz instead of a ratio).
std::string formatParam(const ParamDef& p, int value, bool fixedFrequency);
// Some settings only make sense next to others: an effect parameter's meaning depends on the effect type,
// a pan memory's name lives on the disk.
struct FormatContext {
    bool fixedFrequency = false;
    int fxType = -1;                                    // type of the effect unit this parameter belongs to
    const std::vector<std::string>* panLabels = nullptr;   // 96 labels ("I1 R&L 1", "P1 Center", ...)
};
std::string formatParam(const ParamDef& p, int value, const FormatContext& ctx);
std::string paramLabel(const ParamDef& p, const FormatContext& ctx);   // short label (effect parameters: "Reverb time")
std::string paramName(const ParamDef& p, const FormatContext& ctx);    // full name for screen readers
int effectByteOffset(int unit);                     // voice-record byte of a unit's type (mod 1 = 12 ... reverb 2 = 32)
std::string noteName(int note);                  // Yamaha convention, middle C (60) = C3
std::string controllerName(int assign);          // "Mod wheel (CC 1)", "Aftertouch", "Off"

} // namespace evk
