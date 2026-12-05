// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the FX buses (an Evenkeel addition; the original synth's own effects stay as they were).
// Six send buses, each a chain of up to three effect slots. Every effect type describes its controls once
// (FxParamDef: range, units, which are its main ones), so the slots, the editor, the presets and the modulation table
// work the same for every type. A bus's output (its return) can also feed another bus, as long as that makes no loop.
#pragma once
#include "Space.h"
#include "Echo.h"
#include "Dynamics.h"
#include <array>
#include <memory>
#include <string>
#include <vector>

namespace evk {

constexpr int kFxBuses = 6, kFxSlots = 3, kFxValues = 20;

enum FxType { FxNone, FxSpace, FxEcho, FxChorus, FxFlanger, FxPhaser, FxCompressor, FxNumTypes };
const char* fxTypeName(int type);              // "(empty)", "Space", "Echo", "Chorus", "Flanger", "Phaser", "Compressor"
const char* fxTypeDescription(int type);
// a slot's starting mix. On a send bus every effect starts 100% wet (the dry sound is already in the mix, and the bus adds
// the effect to it); on an insert bus, which takes the sound out of the dry mix, chorus and the like start at half
// (the classic sound is the dry and the swept copy together) and reverb and delay at 30%.
float fxTypeDefaultMix(int type, bool insert = false);
bool fxIsModulation(int type);                 // chorus, flanger, phaser

struct FxParamDef {
    enum Unit { Pct, SignedPct, Hz, Ms, Sec, Semis, Choice, Toggle, Plain, Db, Ratio };
    std::string id, name;
    float lo = 0, hi = 1, def = 0, centre = 0;  // centre: the value at mid-travel (0 = linear)
    Unit unit = Pct;
    std::vector<std::string> choices;          // Choice: the names (lo = 0, hi = count - 1)
    bool main = false;                         // shown on the FX tab's column (and automatable in a DAW)
    std::string tip;
};
const std::vector<FxParamDef>& fxParams(int type);   // at most kFxValues; the first three main ones lead
float fxToValue(const FxParamDef& d, float norm);    // 0..1 -> the control's own units
float fxToNorm(const FxParamDef& d, float value);
std::string fxValueText(const FxParamDef& d, float value);
std::array<int, 3> fxMainParams(int type);           // indices of its (up to) three main controls, -1 if fewer
// whether control i does anything with the others as they are (values in their own units): Space's echo time only in
// the modes that echo, Echo's milliseconds only when not synced ... The editor dims the ones that don't.
bool fxParamActive(int type, const float* values, int i);

struct FxPreset { std::string name, description; int type = FxNone; std::array<float, kFxValues> v{}; float mix = 1; };
const std::vector<FxPreset>& fxPresets();            // every type's, in type order

// one effect, processing a stereo block into its wet signal
class FxUnit {
public:
    virtual ~FxUnit() = default;
    virtual void prepare(double sampleRate, int maxBlock) = 0;
    virtual void reset() = 0;
    virtual void set(const float* values, double bpm) = 0;              // values in the controls' own units
    virtual void process(const float* inL, const float* inR, float* wetL, float* wetR, int n) = 0;   // adds the wet
    virtual bool holding() const { return false; }                      // frozen: keep running even when idle
    virtual void setKeys(const float* const* /*keys16*/) {}             // the parts' sounds this block (sidechains)
};
std::unique_ptr<FxUnit> makeFxUnit(int type);

// one bus: up to three slots in series, each mixing its wet with what came in
class FxBus {
public:
    void prepare(double sampleRate, int maxBlock);
    void setSlot(int slot, int type, const float* values, float mix, double bpm);   // cheap when the type is unchanged
    // in place: the send in, the bus's output (before its return level) out
    void process(float* l, float* r, int n);
    // the 16 parts' sounds this block, before their volume (a compressor keyed on a part listens to it); null: none
    void setKeys(const float* const* keys16) { for (auto& u : unit) if (u) u->setKeys(keys16); }
    int slotType(int s) const { return type[size_t(s)]; }
    bool idle() const { return quiet > idleBlocks; }                  // nothing in and nothing ringing: skipped
private:
    double sr = 48000;
    int maxBlock = 512;
    std::array<int, kFxSlots> type{};
    std::array<float, kFxSlots> mix{};
    std::array<std::unique_ptr<FxUnit>, kFxSlots> unit;
    std::vector<float> wl, wr;
    int quiet = 0, idleBlocks = 0;
};

} // namespace evk
