// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the AI assistant's actions, carried out (see AiTools.h, and AiToolDefs.cpp for what the AI is told).
#include "AiTools.h"
#include "AiToolDefs.h"
#include "PluginProcessor.h"
#include "VoiceParams.h"
#include "VoiceJobs.h"
#include "FmAlgorithms.h"
#include "SongGen.h"
#include <complex>
#include <cmath>
#include <map>
#include <set>

using juce::String;

namespace
{
    String bankKey (int b)
    {
        switch (b)
        {
            case EvenkeelProcessor::BankPreset1: return "preset1";
            case EvenkeelProcessor::BankPreset2: return "preset2";
            case EvenkeelProcessor::BankCard: return "card";
            case EvenkeelProcessor::BankEvenkeel: return "evenkeel";
            case EvenkeelProcessor::BankLibrary: return "library";
            default: return "internal";
        }
    }
    int bankFrom (const juce::var& a, bool& ok)
    {
        ok = true;
        const String b = a.getProperty ("bank", "internal").toString().trim().toLowerCase().removeCharacters (" _-");
        for (int k = 0; k < EvenkeelProcessor::NumBanks; ++k) if (bankKey (k) == b) return k;
        ok = false;
        return EvenkeelProcessor::BankInternal;
    }
    String slotLabel (int bank, int k)
    {
        return bank == EvenkeelProcessor::BankInternal && k < 64 ? String (evk::slotName (k)) : String (k + 1);
    }
    bool hasArg (const juce::var& a, const char* name) { return a.isObject() && a.getDynamicObject()->hasProperty (name); }

    // ---- a small FFT (radix 2, in place) and the measures listen reports
    void fft (std::vector<std::complex<float>>& x)
    {
        const size_t n = x.size();
        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap (x[i], x[j]);
        }
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const float ang = -2.0f * juce::MathConstants<float>::pi / (float) len;
            const std::complex<float> wl (std::cos (ang), std::sin (ang));
            for (size_t i = 0; i < n; i += len)
            {
                std::complex<float> w (1.0f, 0.0f);
                for (size_t k = 0; k < len / 2; ++k, w *= wl)
                {
                    const auto u = x[i + k], v = x[i + k + len / 2] * w;
                    x[i + k] = u + v; x[i + k + len / 2] = u - v;
                }
            }
        }
    }
    struct Spectrum { std::vector<double> power; double binHz = 0; bool ok = false; };
    Spectrum spectrumAt (const std::vector<float>& x, size_t from, double sr)
    {
        constexpr size_t N = 4096;
        Spectrum s;
        if (from + N > x.size()) { if (x.size() < N) return s; from = x.size() - N; }
        std::vector<std::complex<float>> X (N);
        for (size_t i = 0; i < N; ++i) X[i] = x[from + i] * (float) (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * (double) i / N));
        fft (X);
        s.power.resize (N / 2);
        for (size_t k = 0; k < N / 2; ++k) s.power[k] = (double) std::norm (X[k]);
        s.binHz = sr / N; s.ok = true;
        return s;
    }
    // weighted by amplitude, not power: closer to how bright it sounds (by power one strong partial outweighs the rest)
    double centroid (const Spectrum& s)
    {
        double a = 0, b = 0;
        for (size_t k = 1; k < s.power.size(); ++k) { const double m = std::sqrt (s.power[k]); a += m * (double) k * s.binHz; b += m; }
        return b > 0 ? a / b : 0;
    }
    double shareAbove (const Spectrum& s, double hz)
    {
        double hi = 0, all = 1e-30;
        for (size_t k = 1; k < s.power.size(); ++k) { all += s.power[k]; if ((double) k * s.binHz >= hz) hi += s.power[k]; }
        return 10 * std::log10 (hi / all + 1e-12);
    }
    String dB (double v) { return String (v, 1) + " dB"; }
    String ms (double s) { return s < 1.0 ? String (juce::roundToInt (s * 1000)) + " ms" : String (s, 2) + " s"; }
    String hz (double f) { return f >= 1000 ? String (f / 1000, 2) + " kHz" : String (juce::roundToInt (f)) + " Hz"; }
}

// ------------------------------------------------------------------------------------------------------------ dispatch
String AiTools::call (const String& tool, const juce::var& args, bool& err)
{
    err = false;
    const juce::var a = args.isObject() ? args : juce::var (new juce::DynamicObject());
    if (tool == "evenkeel_status") return status();
    if (tool == "list_voices") return listVoices (a, err);
    if (tool == "select_voice") return selectVoice (a, err);
    if (tool == "describe_voice") return describeVoice (err);
    if (tool == "list_parameters") return listParameters (a, err);
    if (tool == "set_parameters") return setParameters (a, err);
    if (tool == "voice_structure") return voiceStructure (a, err);
    if (tool == "listen") return listen (a, err);
    if (tool == "play") return play (a, err);
    if (tool == "undo" || tool == "redo")
    {
        const bool u = tool == "undo";
        if (u ? ! proc.canUndo() : ! proc.canRedo()) return String ("Nothing to ") + tool + ".";
        const String what = u ? proc.undo() : proc.redo();
        proc.sendChangeMessage();
        return (u ? "Undone: " : "Redone: ") + (what.isEmpty() ? String ("the last change") : what) + ".";
    }
    if (tool == "generate_song") return generateSong (a, err);
    if (tool == "transport") return transport (a, err);
    if (tool == "reference") return reference (a, err);
    err = true;
    return "There's no tool called " + tool + ".";
}

// ------------------------------------------------------------------------------------------------------------ status
String AiTools::status()
{
    String s;
    s << "Evenkeel " << JucePlugin_VersionString << ".\n";
    const auto* d = proc.getDisk();
    s << "Disk: " << (d != nullptr ? proc.getDiskFile().getFileName() : String ("none open (open one in Evenkeel, or generate_song opens the most recent)")) << ".\n";
    const auto* ed = proc.getEditDisk();
    const int vi = proc.getEditIndex(), bank = proc.getEditBank();
    if (ed != nullptr && vi >= 0 && vi < (int) ed->voices.size())
    {
        const auto& v = ed->voices[(size_t) vi];
        s << "Voice being edited: " << EvenkeelProcessor::bankName (bank) << " " << slotLabel (bank, vi) << " \"" << String (v.name).trim() << "\", mode "
          << evk::voiceModeName (v.mode) << ", " << (int) v.elements.size() << " element" << (v.elements.size() == 1 ? "" : "s");
        if (! v.elements.empty())
        {
            s << " (";
            for (size_t e = 0; e < v.elements.size(); ++e)
                s << (e ? ", " : "") << (int) e + 1 << " " << (v.elements[e].type == evk::Element::Type::FM ? "FM" : "sample");
            s << ")";
        }
        if (v.isDrumSet) s << " (a drum set)";
        s << ". The window's controls edit element " << proc.getEditElement() + 1 << ".\n";
    }
    else s << "No voice is being edited.\n";
    if (auto* t = proc.params.getRawParameterValue ("tempo")) s << "Tempo " << String (t->load(), 1) << " BPM; the song is " << (proc.isSongPlaying() ? "playing" : "stopped") << ".\n";
    s << "Undo would undo: " << (proc.canUndo() ? proc.undoName() : String ("nothing")) << ". Redo: " << (proc.canRedo() ? proc.redoName() : String ("nothing")) << ".";
    return s;
}

// ------------------------------------------------------------------------------------------------------------ voices
String AiTools::listVoices (const juce::var& a, bool& err)
{
    bool ok;
    const int bank = bankFrom (a, ok);
    if (! ok) { err = true; return "Unknown bank: use internal, preset1, preset2, card, evenkeel or library."; }
    const int n = proc.bankSize (bank);
    if (n <= 0) return EvenkeelProcessor::bankName (bank) + ": no voices here" + (bank == EvenkeelProcessor::BankInternal ? " (no disk open)." : ".");
    String s;
    s << EvenkeelProcessor::bankName (bank) << ", " << n << " voices (number: slot name):\n";
    for (int k = 0; k < n; ++k)
    {
        s << k + 1 << ": " << slotLabel (bank, k) << " " << proc.bankVoiceName (bank, k).trim();
        if (bank == proc.getEditBank() && k == proc.getEditIndex()) s << "  (being edited)";
        if (bank != EvenkeelProcessor::BankInternal && proc.bankVoiceEdited (bank, k)) s << "  (edited)";
        s << "\n";
    }
    return s;
}

String AiTools::selectVoice (const juce::var& a, bool& err)
{
    bool ok;
    const int bank = bankFrom (a, ok);
    if (! ok) { err = true; return "Unknown bank: use internal, preset1, preset2, card, evenkeel or library."; }
    const int n = proc.bankSize (bank), k = (int) a.getProperty ("number", 0) - 1;
    if (k < 0 || k >= n) { err = true; return "There's no voice " + String (k + 1) + " in " + EvenkeelProcessor::bankName (bank) + " (it has " + String (n) + ")."; }
    if (bank == EvenkeelProcessor::BankInternal) proc.selectVoice (k);
    else proc.auditionVoice (bank, k);
    proc.sendChangeMessage();
    return "Now playing and editing " + EvenkeelProcessor::bankName (bank) + " " + slotLabel (bank, k) + " \"" + proc.bankVoiceName (bank, k).trim() + "\".\n" + status();
}

// ------------------------------------------------------------------------------------------------------------ reading settings
namespace
{
    evk::FormatContext contextFor (const evk::DiskImage& d, int rec, int el, const evk::ParamDef& p)
    {
        evk::FormatContext c;
        if (p.scope == evk::ParamDef::Scope::Operator)
        {
            const int k = evk::findParam ("op" + std::to_string (p.op) + "FreqMode");
            int v = 0;
            if (k >= 0 && evk::getParam (d, rec, el, evk::allParams()[(size_t) k], v)) c.fixedFrequency = v != 0;
        }
        if (p.fx >= 0)
        {
            static const char* types[4] = { "mod1Type", "mod2Type", "rev1Type", "rev2Type" };
            const int k = evk::findParam (types[p.fx & 3]);
            int v = 0;
            if (k >= 0 && evk::getParam (d, rec, 0, evk::allParams()[(size_t) k], v)) c.fxType = v;
        }
        return c;
    }
    String rangeText (const evk::ParamDef& p)
    {
        String r = String (p.min) + ".." + String (p.max);
        if (p.show == evk::ParamDef::Show::Choice && ! p.choices.empty())
        {
            r << " (";
            for (size_t i = 0; i < p.choices.size(); ++i) r << (i ? ", " : "") << (p.min + (int) i) << " " << p.choices[i];
            r << ")";
        }
        return r;
    }
}

String AiTools::describeVoice (bool& err)
{
    const auto* d = proc.getEditDisk();
    const int vi = proc.getEditIndex(), bank = proc.getEditBank();
    if (d == nullptr || vi < 0 || vi >= (int) d->voices.size()) { err = true; return "No voice is being edited: choose one (select_voice) or open a disk in Evenkeel."; }
    const auto& v = d->voices[(size_t) vi];
    String s;
    s << EvenkeelProcessor::bankName (bank) << " " << slotLabel (bank, vi) << " \"" << String (v.name).trim() << "\": mode " << evk::voiceModeName (v.mode)
      << (v.isMono() ? " (one note at a time)" : "") << ", volume " << v.volume << ".\n";
    if (v.isDrumSet) s << "A drum set: each key plays its own wave (Drum keys page; list_parameters job 'Drum').\n";
    const auto& defs = evk::allParams();
    auto showGroup = [&] (int el, const std::function<bool (const evk::ParamDef&)>& want)
    {
        String lastGroup, line;
        for (const auto& p : defs)
        {
            if (! want (p) || p.multi()) continue;
            int val = 0;
            const int e = p.scope == evk::ParamDef::Scope::Common ? 0 : el;
            if (! evk::getParam (*d, vi, e, p, val)) continue;
            const auto ctx = contextFor (*d, vi, e, p);
            const String grp = String (p.group.empty() ? p.section : p.group);
            if (grp != lastGroup) { if (line.isNotEmpty()) s << line << "\n"; line = "  " + grp + ": "; lastGroup = grp; }
            else line << ", ";
            line << String (evk::paramLabel (p, ctx)) << " " << String (evk::formatParam (p, val, ctx));
        }
        if (line.isNotEmpty()) s << line << "\n";
    };
    for (size_t e = 0; e < v.elements.size(); ++e)
    {
        const auto& el = v.elements[e];
        s << "Element " << (int) e + 1 << ": ";
        if (el.type == evk::Element::Type::FM)
        {
            s << "FM, algorithm " << el.fm.algNum;
            const auto sum = evk::algorithmSummary (el.fm.algNum);
            if (! sum.empty()) s << " (" << String (sum) << "; > means modulates)";
            const auto car = evk::algorithmCarriers (el.fm.algNum);
            if (! car.empty())
            {
                s << ". Carriers (heard): ";
                for (size_t i = 0; i < car.size(); ++i) s << (i ? ", " : "") << "op" << car[i];
                s << "; the others are modulators (they shape the timbre)";
            }
            s << ".\n";
        }
        else s << "sample (WM).\n";
        if (el.type == evk::Element::Type::FM)
            showGroup ((int) e, [] (const evk::ParamDef& p) { return p.core() && p.scope != evk::ParamDef::Scope::Common; });
        else
        {
            static const std::set<std::string> wm { "sWave", "sSource", "sFine", "sR1", "sR2", "sL2", "sR3", "sL3", "sR4", "sRR", "sVel",
                                                     "sf1Type", "sf1Cutoff", "sf2Type", "sf2Cutoff", "sResonance", "sLfoWave", "sLfoSpeed", "sLfoDelay",
                                                     "sLfoPmd", "sLfoAmd", "sLfoFmd", "sPegL0", "sPegR1" };
            showGroup ((int) e, [] (const evk::ParamDef& p) { return wm.count (p.id) > 0; });
        }
        showGroup ((int) e, [] (const evk::ParamDef& p) { return p.id == "elementLevel" || p.id == "elDetune" || p.id == "elShift" || p.id == "elPan"; });
    }
    s << "Voice-wide:\n";
    showGroup (0, [] (const evk::ParamDef& p) { return p.scope == evk::ParamDef::Scope::Common && (p.core() || (p.fx >= 0 ? p.fxIndex < 0 : String (p.id).endsWith ("Type") || String (p.id).endsWith ("Lvl"))); });
    bool anyRoute = false;
    for (const auto& sl : v.matrix.slot)
        if (sl.active())
        {
            if (! anyRoute) { s << "Mod matrix (Evenkeel's own addition): "; anyRoute = true; } else s << "; ";
            s << evk::modSourceName (sl.source) << " -> " << evk::modDestName (sl.dest) << " " << sl.amount << "%";
        }
    if (anyRoute) s << ".\n";
    for (int e = 0; e < 4; ++e)
        for (int k = 0; k < 7; ++k)
        {
            const auto& ms = v.matrix.models.at[(size_t) e][(size_t) k];
            if (! ms.on()) continue;
            s << "Model engine (Evenkeel's own addition, set on the Models tab): element " << (e + 1) << " "
              << (k == evk::VoiceModels::kSample ? String ("in place of its wave") : "OP" + String (k + 1) + " in place of its sine")
              << ": " << evk::modelTitle (ms.type);
            String sep = " (";
            for (const auto& p : evk::modelParams (ms.type)) { s << sep << p.name << " " << String (evk::modelParamText (ms, p)); sep = ", "; }
            s << ").\n";
        }
    s << "(list_parameters shows every setting with its id and range.)";
    return s;
}

String AiTools::listParameters (const juce::var& a, bool& err)
{
    const auto* d = proc.getEditDisk();
    const int vi = proc.getEditIndex();
    if (d == nullptr || vi < 0 || vi >= (int) d->voices.size()) { err = true; return "No voice is being edited."; }
    const auto& v = d->voices[(size_t) vi];
    const int el = hasArg (a, "element") ? (int) a.getProperty ("element", 1) - 1 : proc.getEditElement();
    if (! v.isDrumSet && (el < 0 || el >= juce::jmax (1, (int) v.elements.size()))) { err = true; return "The voice has " + String ((int) v.elements.size()) + " element(s)."; }
    const String job = a.getProperty ("job", "").toString().trim(), search = a.getProperty ("search", "").toString().trim();
    const bool changedOnly = (bool) a.getProperty ("changed_only", false);
    juce::StringArray words; words.addTokens (search.toLowerCase(), " ,", "");
    words.removeEmptyStrings();
    String s;
    int shown = 0, matched = 0;
    String lastJob;
    for (const auto& p : evk::allParams())
    {
        if (p.multi()) continue;
        if (job.isNotEmpty() && ! String (p.job).containsIgnoreCase (job)) continue;
        const String hay = (String (p.id) + " " + p.name + " " + p.section + " " + p.label).toLowerCase();
        bool all = true;
        for (auto& w : words) all = all && hay.contains (w);
        if (! all) continue;
        const int e = p.scope == evk::ParamDef::Scope::Common ? 0 : el;
        int val = 0;
        if (! evk::getParam (*d, vi, e, p, val)) continue;
        int orig = val;
        const bool hasOrig = evk::getOriginalParam (*d, vi, e, p, orig);
        if (changedOnly && (! hasOrig || orig == val)) continue;
        ++matched;
        if (shown >= 220) continue;
        if (p.job != lastJob.toStdString()) { s << "== " << String (p.job) << (p.scope == evk::ParamDef::Scope::Common ? " (voice-wide)" : "") << "\n"; lastJob = String (p.job); }
        const auto ctx = contextFor (*d, vi, e, p);
        s << p.id << " | " << String (evk::paramName (p, ctx)) << " | " << val << " = " << String (evk::formatParam (p, val, ctx)) << " | " << rangeText (p);
        if (hasOrig && orig != val) s << " | original " << orig;
        s << "\n";
        ++shown;
    }
    if (matched == 0) return "No settings match on element " + String (el + 1) + (job.isNotEmpty() ? " in job '" + job + "'" : String()) + (search.isNotEmpty() ? " for '" + search + "'" : String())
                             + ". Jobs: " + juce::StringArray ([] { juce::StringArray j; for (auto& x : evk::editJobs()) j.add (x); return j; }()).joinIntoString (", ") + ".";
    String head = "Element " + String (el + 1) + " (" + (v.isDrumSet ? String ("drum key ") + String (el + 1) : (el < (int) v.elements.size() && v.elements[(size_t) el].type == evk::Element::Type::FM ? String ("FM") : String ("sample"))) + "). "
                  "id | name | raw value = meaning | range (choices)\n";
    if (matched > shown) head << "(" << matched << " match; the first " << shown << " shown: narrow with job or search.)\n";
    return head + s;
}

// ------------------------------------------------------------------------------------------------------------ changing settings
String AiTools::setParameters (const juce::var& a, bool& err)
{
    auto* d = proc.vdisk();
    const int vi = proc.vidx();
    if (d == nullptr || vi < 0 || vi >= (int) d->voices.size()) { err = true; return "No voice is being edited."; }
    const auto* changes = a.getProperty ("changes", juce::var()).getArray();
    if (changes == nullptr || changes->isEmpty()) { err = true; return "changes is empty: give a list of { id, element, value }."; }
    const auto& defs = evk::allParams();
    struct Change { int def; int element; int value; };
    std::vector<Change> todo;
    juce::StringArray problems;
    for (const auto& c : *changes)
    {
        const String id = c.getProperty ("id", "").toString().trim();
        const int k = evk::findParam (id.toStdString());
        if (k < 0) { problems.add ("no setting with id '" + id + "' (list_parameters gives the ids)"); continue; }
        const auto& p = defs[(size_t) k];
        if (p.multi()) { problems.add (id + " is a multi's setting: not available here"); continue; }
        const int el = p.scope == evk::ParamDef::Scope::Common ? 0 : (c.hasProperty ("element") ? (int) c.getProperty ("element", 1) - 1 : proc.getEditElement());
        const juce::var raw = c.getProperty ("value", juce::var());
        int value = 0;
        if (raw.isString())
        {
            const String t = raw.toString().trim();
            bool found = false;
            for (size_t i = 0; i < p.choices.size() && ! found; ++i)
                if (t.equalsIgnoreCase (String (p.choices[i]))) { value = p.min + (int) i; found = true; }
            if (! found && t.containsOnly ("-0123456789")) { value = t.getIntValue(); found = true; }
            if (! found) { problems.add (id + ": '" + t + "' isn't one of its choices: " + rangeText (p)); continue; }
        }
        else if (raw.isInt() || raw.isInt64() || raw.isDouble()) value = juce::roundToInt ((double) raw);
        else { problems.add (id + ": no value"); continue; }
        if (value < p.min || value > p.max) { problems.add (id + " = " + String (value) + " is outside its range " + rangeText (p)); continue; }
        auto* img = proc.imageFor (p);
        if (img == nullptr || proc.recordFor (p) < 0 || evk::paramByteIndex (*img, proc.recordFor (p), el, p) < 0)
        { problems.add (id + " doesn't apply to element " + String (el + 1) + (el < (int) d->voices[(size_t) vi].elements.size() ? String (d->voices[(size_t) vi].elements[(size_t) el].type == evk::Element::Type::FM ? " (an FM element)" : " (a sample element)") : String (" (there isn't one)"))); continue; }
        todo.push_back ({ k, el, value });
    }
    if (! problems.isEmpty()) { err = true; return "Nothing changed: " + problems.joinIntoString ("; ") + "."; }

    // before, for the report
    juce::StringArray report;
    std::vector<std::pair<int, String>> befores;
    for (const auto& c : todo)
    {
        const auto& p = defs[(size_t) c.def];
        int v = 0; evk::getParam (*proc.imageFor (p), proc.recordFor (p), c.element, p, v);
        befores.push_back ({ v, String (evk::formatParam (p, v, contextFor (*proc.imageFor (p), proc.recordFor (p), c.element, p))) });
    }
    EvenkeelProcessor::EditStep st;
    {
        const juce::SpinLock::ScopedLockType lock (proc.synthLock);
        std::map<long, uint8_t> before;
        for (const auto& c : todo)
        {
            const auto& p = defs[(size_t) c.def];
            auto* img = proc.imageFor (p);
            const long at = evk::paramByteIndex (*img, proc.recordFor (p), c.element, p);
            if (! before.count (at)) before[at] = img->raw[(size_t) at];
            evk::setParam (*img, proc.recordFor (p), c.element, p, c.value);
        }
        for (const auto& [at, b] : before)
            if (d->raw[(size_t) at] != b) st.bytes.push_back ({ at, b, d->raw[(size_t) at] });
        if (! st.bytes.empty()) { proc.synth.voiceDataChanged(); proc.rack.voiceDataChanged(); proc.refreshEffects(); }
    }
    for (size_t i = 0; i < todo.size(); ++i)
    {
        const auto& p = defs[(size_t) todo[i].def];
        int v = 0; evk::getParam (*proc.imageFor (p), proc.recordFor (p), todo[i].element, p, v);
        report.add (String (p.name) + (p.scope == evk::ParamDef::Scope::Common ? String() : " (element " + String (todo[i].element + 1) + ")") + ": "
                    + befores[i].second + " -> " + String (evk::formatParam (p, v, contextFor (*proc.imageFor (p), proc.recordFor (p), todo[i].element, p)))
                    + " (" + String (befores[i].first) + " -> " + String (v) + ")");
    }
    if (st.bytes.empty()) return "Already so, nothing changed:\n" + report.joinIntoString ("\n");
    st.voice = vi; st.bank = proc.editBank; st.element = proc.editElement; st.param = -1; st.time = 0;
    const String desc = a.getProperty ("description", "").toString().trim();
    st.what = "AI: " + (desc.isNotEmpty() ? desc : (todo.size() == 1 ? String (defs[(size_t) todo[0].def].name) : String ((int) todo.size()) + " settings"));
    proc.undoStack.push_back (std::move (st));
    if (proc.undoStack.size() > 500) proc.undoStack.erase (proc.undoStack.begin());
    proc.redoStack.clear();
    if (proc.editBank != EvenkeelProcessor::BankInternal) proc.editedBank (proc.editBank);
    proc.syncParamsFromVoice();
    ++proc.editSerial;
    proc.sendChangeMessage();
    return "Changed (one undo step, \"" + proc.undoName() + "\"):\n" + report.joinIntoString ("\n");
}

String AiTools::voiceStructure (const juce::var& a, bool& err)
{
    const String action = a.getProperty ("action", "").toString();
    const auto* d = proc.getEditDisk();
    const int vi = proc.getEditIndex();
    if (d == nullptr || vi < 0 || vi >= (int) d->voices.size()) { err = true; return "No voice is being edited."; }
    const int elements = (int) d->voices[(size_t) vi].elements.size();
    const int el = (int) a.getProperty ("element", proc.getEditElement() + 1) - 1;
    auto needElement = [&]() -> bool { if (el < 0 || el >= elements) { err = true; return false; } return true; };
    if (action == "set_mode")
    {
        const int mode = (int) a.getProperty ("mode", -1);
        if (mode < 0 || mode >= evk::kVoiceModes) { err = true; return "mode is 0-10 (see the tool's description)."; }
        String why;
        if (! proc.setVoiceMode (mode, why)) { err = true; return "The mode didn't change: " + why; }
        proc.sendChangeMessage();
        return "The voice is now " + String (evk::voiceModeName (mode)) + " (one undo step).\n" + status();
    }
    if (action == "set_algorithm")
    {
        if (! needElement()) return "There's no element " + String (el + 1) + ".";
        if (d->voices[(size_t) vi].elements[(size_t) el].type != evk::Element::Type::FM) { err = true; return "Element " + String (el + 1) + " is a sample element: algorithms are for FM elements."; }
        const int n = (int) a.getProperty ("algorithm", 0);
        proc.setEditElement (el);
        if (! proc.setAlgorithm (n)) { err = true; return "Algorithm " + String (n) + " couldn't be set (1-45)."; }
        proc.sendChangeMessage();
        return "Element " + String (el + 1) + " now uses algorithm " + String (n) + " (" + String (evk::algorithmSummary (n)) + ") (one undo step).";
    }
    if (action == "init_element")
    {
        if (! needElement()) return "There's no element " + String (el + 1) + ".";
        if (! proc.initElement (el)) { err = true; return "Element " + String (el + 1) + " couldn't be initialised."; }
        proc.sendChangeMessage();
        return "Element " + String (el + 1) + " is a fresh element now (one undo step).";
    }
    if (action == "edit_element")
    {
        if (! needElement()) return "There's no element " + String (el + 1) + ".";
        proc.setEditElement (el);
        proc.sendChangeMessage();
        return "The window's controls now edit element " + String (el + 1) + ".";
    }
    err = true;
    return "action is set_mode, set_algorithm, init_element or edit_element.";
}

// ------------------------------------------------------------------------------------------------------------ hearing it
String AiTools::listen (const juce::var& a, bool& err)
{
    const int note = juce::jlimit (0, 127, (int) a.getProperty ("note", 60));
    const int vel = juce::jlimit (1, 127, (int) a.getProperty ("velocity", 100));
    const double hold = juce::jlimit (0.05, 10.0, (double) a.getProperty ("seconds", 1.5));
    const int code = proc.currentVoiceCode();
    if (code < 0) { err = true; return "No voice is being edited."; }
    String why;
    auto copy = proc.makeBounceCopy (why);
    if (copy == nullptr) { err = true; return "Couldn't render: " + why; }
    copy->setPartVoice (0, code);
    constexpr double sr = 48000.0;
    const auto buf = copy->renderNote (0, note, vel, hold, 6.0, sr);
    std::vector<float> x ((size_t) buf.getNumSamples());
    for (int i = 0; i < buf.getNumSamples(); ++i) x[(size_t) i] = 0.5f * (buf.getSample (0, i) + buf.getSample (1, i));
    float peak = 0;
    for (float v : x) peak = std::max (peak, std::abs (v));
    String s;
    s << "Note " << String (evk::noteName (note)) << " (" << note << "), velocity " << vel << ", held " << String (hold, 2) << " s:\n";
    if (peak < 1.0e-4f) return s + "Silent (peak below -80 dBFS): check the element levels, the operator levels of the carriers, the voice volume, the key and velocity range.";
    // level envelope in 5 ms frames
    const size_t F = 240;
    std::vector<double> env;
    for (size_t i = 0; i + F <= x.size(); i += F)
    {
        double e = 0; for (size_t j = 0; j < F; ++j) e += (double) x[i + j] * x[i + j];
        env.push_back (10 * std::log10 (e / F + 1e-20));
    }
    const size_t holdF = std::min (env.size(), (size_t) (hold * sr / F));
    size_t pk = 0; for (size_t i = 0; i < holdF; ++i) if (env[i] > env[pk]) pk = i;
    const double top = env[pk];
    size_t att = 0; while (att < pk && env[att] < top - 3) ++att;
    double heldEnd = top;
    if (holdF > 10) { double m = 0; for (size_t i = holdF - 10; i < holdF; ++i) m += env[i]; heldEnd = m / 10; }
    size_t rel = holdF; while (rel < env.size() && env[rel] > top - 40) ++rel;
    s << "Peak " << dB (20 * std::log10 (peak)) << "FS. Loudest at " << ms ((double) pk * F / sr) << " (" << dB (top + 3.0103) << " RMS-ish).\n";
    s << "Attack: within 3 dB of its loudest after " << ms ((double) att * F / sr) << ".\n";
    s << "While held: " << (heldEnd > top - 1.5 ? String ("stays at about its loudest") : "falls " + dB (top - heldEnd) + " by the release") << ".\n";
    if (holdF < env.size() && env[holdF] <= top - 40) s << "Release: it had already died away (40 dB down) before the key was let go.\n";
    else if (rel >= env.size()) s << "Release: still sounding when the render stopped (" << ms ((double) (env.size() - holdF) * F / sr) << " after the key let go): a long tail.\n";
    else s << "Release: 40 dB down " << ms ((double) (rel - holdF) * F / sr) << " after the key let go.\n";
    const auto sa = spectrumAt (x, 0, sr);
    const auto sh = spectrumAt (x, (size_t) std::max (0.0, std::min (hold * 0.6, hold - 0.09) * sr), sr);
    if (sa.ok) s << "Brightness, attack (first 85 ms): centroid " << hz (centroid (sa)) << ", above 4 kHz " << dB (shareAbove (sa, 4000)) << " of the energy.\n";
    if (sh.ok)
    {
        s << "Brightness, held: centroid " << hz (centroid (sh)) << ", above 4 kHz " << dB (shareAbove (sh, 4000)) << ".\n";
        size_t best = 1; for (size_t k = 2; k < sh.power.size(); ++k) if (sh.power[k] > sh.power[best]) best = k;
        s << "Strongest partial (held): " << hz ((double) best * sh.binHz) << ".\nSpectrum held, octave bands relative to the loudest band:";
        const double bands[] = { 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
        double e[9] {}, mx = 1e-30;
        for (int b = 0; b < 9; ++b)
        {
            for (size_t k = 1; k < sh.power.size(); ++k) { const double f = (double) k * sh.binHz; if (f >= bands[b] / std::sqrt (2.0) && f < bands[b] * std::sqrt (2.0)) e[b] += sh.power[k]; }
            mx = std::max (mx, e[b]);
        }
        for (int b = 0; b < 9; ++b) s << " " << (bands[b] >= 1000 ? String ((int) (bands[b] / 1000)) + "k" : String ((int) bands[b])) << " " << (e[b] > 0 ? String (juce::roundToInt (10 * std::log10 (e[b] / mx))) : String ("-inf"));
        s << " (dB).\n";
    }
    // movement while held: level wobble about its own slow shape, and brightness over time
    if (holdF > att + 40)
    {
        double sq = 0; int n = 0;
        for (size_t i = att + 20; i + 20 < holdF; ++i)
        {
            double m = 0; for (size_t j = i - 20; j <= i + 20; ++j) m += env[j];
            const double dv = env[i] - m / 41; sq += dv * dv; ++n;
        }
        std::vector<double> cents;
        for (double t = (double) (att * F) / sr + 0.05; t + 0.09 < hold; t += 0.05)
            if (auto sp = spectrumAt (x, (size_t) (t * sr), sr); sp.ok) cents.push_back (centroid (sp));
        double cm = 0, cs = 0;
        for (double c : cents) cm += c;
        if (! cents.empty()) { cm /= (double) cents.size(); for (double c : cents) cs += (c - cm) * (c - cm); cs = std::sqrt (cs / (double) cents.size()); }
        s << "Movement while held: level wobble " << dB (n ? std::sqrt (sq / n) : 0) << " (above ~1 dB: tremolo or beating), brightness wobble " << hz (cs)
          << (cents.size() > 2 ? String (", brightness from ") + hz (cents.front()) + " to " + hz (cents.back()) : String()) << ".";
    }
    return s;
}

String AiTools::play (const juce::var& a, bool&)
{
    std::vector<int> notes;
    if (auto* arr = a.getProperty ("notes", juce::var()).getArray()) for (auto& n : *arr) notes.push_back (juce::jlimit (0, 127, (int) n));
    if (notes.empty()) notes.push_back (60);
    const float vel = juce::jlimit (1, 127, (int) a.getProperty ("velocity", 100)) / 127.0f;
    const int msHeld = juce::roundToInt (1000 * juce::jlimit (0.05, 10.0, (double) a.getProperty ("seconds", 1.5)));
    for (int n : notes) proc.keyboardState.noteOn (1, n, vel);
    auto* kb = &proc.keyboardState;
    juce::Timer::callAfterDelay (msHeld, [kb, notes] { for (int n : notes) kb->noteOff (1, n, 0.0f); });
    String s = "Playing";
    for (int n : notes) s << " " << String (evk::noteName (n));
    return s + " for " + String (msHeld / 1000.0, 2) + " s, out loud.";
}

// ------------------------------------------------------------------------------------------------------------ songs
String AiTools::generateSong (const juce::var& a, bool& err)
{
    const auto& gs = evk::genGenres();
    const String want = a.getProperty ("genre", "").toString().trim();
    if (want.isEmpty() || want.equalsIgnoreCase ("list"))
    {
        juce::StringArray names; for (auto& g : gs) names.add (g.name);
        err = want.isEmpty();
        return "Genres: " + names.joinIntoString (", ") + ".";
    }
    int genre = -1;
    for (size_t i = 0; i < gs.size() && genre < 0; ++i) if (want.equalsIgnoreCase (String (gs[i].name))) genre = (int) i;
    for (size_t i = 0; i < gs.size() && genre < 0; ++i) if (String (gs[i].name).containsIgnoreCase (want)) genre = (int) i;
    if (genre < 0) { err = true; return "No genre called '" + want + "': call with genre 'list' for the names."; }
    if (proc.getDisk() == nullptr)
        for (auto& path : proc.recentFiles())                                  // as the Generate window does
            if (juce::File f (path); f.existsAsFile() && ! f.hasFileExtension ("evksession"))
            {
                String e;
                if (proc.loadDisk (f, e)) break;
            }
    if (proc.getDisk() == nullptr) { err = true; return "A song needs voices: open a disk in Evenkeel first (File > Open disk)."; }
    evk::GenSettings s;
    s.genre = genre;
    const String len = a.getProperty ("length", "medium").toString().toLowerCase();
    s.length = len == "short" ? 0 : len == "long" ? 2 : 1;
    s.tempo = juce::jlimit (0, 240, (int) a.getProperty ("tempo", 0));
    s.density = juce::jlimit (0, 100, (int) a.getProperty ("density", 50));
    s.weirdness = juce::jlimit (0, 100, (int) a.getProperty ("weirdness", 30));
    s.movement = juce::jlimit (0, 100, (int) a.getProperty ("movement", 50));
    s.expression = juce::jlimit (0, 100, (int) a.getProperty ("expression", 50));
    s.tone = juce::jlimit (-50, 50, (int) a.getProperty ("tone", 0));
    s.seed = (uint32_t) juce::Random::getSystemRandom().nextInt (1 << 30) + 1;
    s.detailSeed = (uint32_t) juce::Random::getSystemRandom().nextInt (1 << 30) + 1;
    const String said = proc.generateSong (s);
    if (said.isEmpty()) { err = true; return "The song couldn't be made."; }
    proc.sendChangeMessage();
    return "Made a " + String (gs[(size_t) genre].name) + " song (one undo step; transport action play starts it):\n" + said;
}

String AiTools::transport (const juce::var& a, bool& err)
{
    String s;
    if (hasArg (a, "tempo"))
    {
        const float bpm = juce::jlimit (40.0f, 240.0f, (float) (double) a.getProperty ("tempo", 120.0));
        if (auto* p = proc.params.getParameter ("tempo")) p->setValueNotifyingHost (p->convertTo0to1 (bpm));
        s << "Tempo " << String (bpm, 1) << " BPM. ";
    }
    const String act = a.getProperty ("action", "").toString();
    if (act == "play") { proc.songPlay(); s << "Playing the song."; }
    else if (act == "stop") { proc.songStop(); s << "Stopped."; }
    else if (act.isNotEmpty()) { err = true; return "action is play or stop."; }
    return s.isEmpty() ? "Nothing to do: give tempo and/or action." : s.trim();
}

// ------------------------------------------------------------------------------------------------------------ reference
String AiTools::reference (const juce::var& a, bool& err)
{
    const String t = a.getProperty ("topic", "").toString().toLowerCase();
    if (t == "algorithms")
    {
        String s = "The 45 FM algorithms (> means modulates; out: the carriers you hear). set via voice_structure set_algorithm.\n";
        for (int n = 1; n <= 45; ++n) s << n << ": " << String (evk::algorithmSummary (n)) << "\n";
        return s;
    }
    if (t == "modes")
    {
        String s = "Voice modes (voice_structure set_mode):\n";
        for (int m = 0; m < evk::kVoiceModes; ++m) s << m << ": " << evk::voiceModeName (m) << ", " << evk::voiceModeElements (m) << " element(s)\n";
        return s + "FM elements are FM (six operators); WM elements play a sampled wave. Four-element modes fit only in slots D1-D16; mono modes play one note at a time.";
    }
    if (t == "jobs")
    {
        std::map<std::string, int> count;
        for (auto& p : evk::allParams()) ++count[p.job];
        String s = "Edit pages (list_parameters job), with how many settings each has:\n";
        for (auto& j : evk::editJobs()) s << String (j) << " (" << count[j] << ")\n";
        return s;
    }
    if (t == "sound design")
        return R"(Sound design on the SY77 / Evenkeel.

A voice has 1, 2 or 4 elements (layers), each FM or sample (WM), set by its mode. Each element has its own level, detune, note shift, key and velocity range and pan ("Element level and key range"). Voice-wide: volume, pitch bend range and the controllers (what the mod wheel, aftertouch and so on do), portamento, and the effects (two modulation effects, two reverbs/delays).

FM elements (six operators):
- The algorithm says which operators modulate which. Carriers are heard; modulators change the carriers' timbre. A modulator's output Level (job "Output level and scaling", opNLevel 0-127) is how bright and harsh the sound is: higher is brighter. Feedback and input levels (job "Algorithm and inputs", 0-7) add grit.
- Frequency (job "Oscillator"): Coarse is the ratio to the note (x0.5, x1, x2, x3 ...), Fine nudges it, Detune makes small beating. Whole-number ratios sound harmonic (strings, brass, organs); odd ratios such as x3.5 or x1.41 sound metallic (bells, gongs). Mode fixed: the operator stays at one frequency (percussive clicks, formants). Wave: the operator's waveform (sine is the classic).
- Each operator has its own envelope (job "Envelope"): Delay, Level 0 (where it starts), then Rate 1 to Level 1, Rate 2 to Level 2, Rate 3 to Level 3, Rate 4 to Level 4 (held while the key is down), then on release Release 1 to Release level 1 and Release 2 to Release level 2. Rates 0-63: HIGHER IS FASTER (63 is instant). Levels 0-63: 63 is full. A carrier's envelope is the loudness over time; a modulator's envelope is the brightness over time (a modulator that decays fast gives a bright attack that mellows: plucks, pianos, brass). Rate scaling makes high notes faster.
- Sensitivity: velocity on each operator's level (harder = louder, or brighter on a modulator), and how much the LFO moves it.
- LFO (job "LFO"): Speed, Delay (how long before it comes in), Pitch depth (vibrato), Amp depth (tremolo), Filter depth (wah); the operators' sensitivity decides who feels it. A sub LFO adds pitch movement too.
- Pitch envelope (job "Pitch envelope"): Level 0 is where the pitch starts, Rates and Levels move it (0 = the note's own pitch); Range how far it can go. Small scoops make brass and voices speak.
- Filters (job "Filters"): two per element (low pass, high pass...), Cutoff 0-127 (lower is darker), Resonance 0-99 (a peak at the cutoff: squelch, nasal), each with its own envelope (Levels -64..63 are offsets to the cutoff, Rates higher is faster) and key scaling. Moving the cutoff with its envelope gives a sweep.

Sample (WM) elements: a Wave (a sampled instrument or a waveform), its own amplitude envelope (Rates higher is faster; Level 2-3 the decay and sustain), pitch envelope, LFO and two filters, as above.

Recipes (then listen to check):
- Pluck or percussive: carriers Rate 1 = 63, Level 1 = 63, Rate 2 around 25-40 down to Level 2 = 0, Release fast (40-63). A modulator decaying a little faster than the carrier gives the bright start.
- Pad: carriers Rate 1 around 15-30 (slow swell), Levels 1-4 high (55-63), Release 15-30 (a long tail); two elements detuned a few steps (elDetune +-2 or 3) for width; a slow LFO on the filter or a little pitch.
- Brighter: raise the modulators' Levels or the filters' Cutoff, or lower a low pass's resonance-free darkness; darker: the reverse. About 8-10 steps of modulator level is a clear change.
- Bell: a modulator at an odd ratio (x3.5, x1.41), carriers with an instant attack and a long Rate 2 decay to 0, no sustain.
- Brass: a pitch envelope starting a little flat and rising fast, modulators whose envelope rises a bit slower than the carriers (the brightness swells in), velocity on modulator levels.
- Organ: carriers at x0.5, x1, x2, x3 (drawbars) with flat envelopes (Rate 1 = 63, all Levels 63, Release fast), little or no modulation.
- Warmer: lower the cutoff a little, lower the highest modulator a few steps, add a little detune between elements.
- Wider or richer: two elements, detuned, panned apart; or the chorus or ensemble modulation effect.)";
    err = true;
    return "topic is 'sound design', 'algorithms', 'modes' or 'jobs'.";
}
