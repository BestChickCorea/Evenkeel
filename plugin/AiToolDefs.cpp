// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the AI assistant's actions (see AiToolDefs.h). The words here are what the AI reads to decide which action
// to use and how: plain, exact, with the units and numbering it needs.
#include "AiToolDefs.h"

namespace evkai {

const char* instructions()
{
    return R"(Evenkeel is a software synthesizer: an emulation of the Yamaha SY77 (FM and sample synthesis) with a song sequencer, effects and a song generator. These tools work the copy of Evenkeel open on this computer: they read and change the voice being edited, play and measure it, and make songs.

How to work:
- Start with evenkeel_status, then describe_voice to see the voice being edited. Use list_parameters (filter by job or search words) before changing anything you haven't seen: every setting has an id, a range and a meaning there.
- Change settings with set_parameters, several at once, in raw values within each range. Each call is one undo step, and nothing is saved to a file: the person keeps or reverts it in Evenkeel.
- You can't hear. After a change, call listen: it plays a note offline and reports level, attack, decay and release times, brightness and the spectrum. Compare before and after to check a change did what you meant.
- Read reference (topic "sound design") for how the SY77's settings shape a sound: envelope rates (higher is faster), levels, filters, the FM algorithms.
- Numbers you show the person: voices as their slot (A1-D16) and name, elements and operators from 1.
- Undo puts back the last change, yours or the person's. Say what you changed in plain words.)";
}

const char* toolsJson()
{
    return R"JSON([
{
  "name": "evenkeel_status",
  "title": "What's open in Evenkeel",
  "description": "What Evenkeel has open: the disk, the voice being edited (bank, slot, name, mode, its elements), which element the controls edit, the tempo, whether the song is playing, and what Undo and Redo would do. Call this first.",
  "inputSchema": { "type": "object", "properties": {} },
  "annotations": { "readOnlyHint": true, "openWorldHint": false }
},
{
  "name": "list_voices",
  "title": "List the voices in a bank",
  "description": "The voices in a bank, by slot and name. Banks: internal (the open disk, A1-D16), preset1 and preset2 (the SY77's factory voices), card, evenkeel (Evenkeel's own voices), library (My voices).",
  "inputSchema": { "type": "object", "properties": {
    "bank": { "type": "string", "enum": ["internal", "preset1", "preset2", "card", "evenkeel", "library"], "description": "Which bank (default internal)" } } },
  "annotations": { "readOnlyHint": true, "openWorldHint": false }
},
{
  "name": "select_voice",
  "title": "Choose the voice to play and edit",
  "description": "Chooses the voice Evenkeel plays and edits, as clicking it in the voice list does. A voice in another bank than internal is edited there (Evenkeel keeps the person's version beside the bank's own).",
  "inputSchema": { "type": "object", "properties": {
    "bank": { "type": "string", "enum": ["internal", "preset1", "preset2", "card", "evenkeel", "library"], "description": "Which bank (default internal)" },
    "number": { "type": "integer", "minimum": 1, "description": "The voice's number in the bank, from 1 (internal: 1 = A1, 17 = B1, 64 = D16)" } },
    "required": ["number"] },
  "annotations": { "readOnlyHint": false, "destructiveHint": false, "idempotentHint": true, "openWorldHint": false }
},
{
  "name": "describe_voice",
  "title": "Describe the voice being edited",
  "description": "The voice being edited in readable form: its mode and volume, each element (FM: algorithm and wiring, which operators are carriers; sample: wave), each element's main settings with their values in real units, the effects and Evenkeel's mod matrix routes.",
  "inputSchema": { "type": "object", "properties": {} },
  "annotations": { "readOnlyHint": true, "openWorldHint": false }
},
{
  "name": "list_parameters",
  "title": "List settings with ids, ranges and values",
  "description": "The voice's settings for one element: id, full name, current value (raw and in real units), range and choices. Filter with job (an edit page, e.g. 'Envelope', 'Filters', 'Oscillator', 'Effects', 'Voice controllers') and/or search (words in the id or name, e.g. 'op1', 'cutoff', 'attack'). Use the ids and raw values with set_parameters.",
  "inputSchema": { "type": "object", "properties": {
    "element": { "type": "integer", "minimum": 1, "maximum": 4, "description": "Element number from 1 (default: the one being edited)" },
    "job": { "type": "string", "description": "Part of an edit page's name" },
    "search": { "type": "string", "description": "Words to find in the id or name (all of them)" },
    "changed_only": { "type": "boolean", "description": "Only settings that differ from the voice's original (default false)" } } },
  "annotations": { "readOnlyHint": true, "openWorldHint": false }
},
{
  "name": "set_parameters",
  "title": "Change settings of the voice",
  "description": "Changes settings of the voice being edited, all as one undo step. Each change: id (from list_parameters), element (from 1; default the one being edited; ignored for voice-wide settings) and value (the raw number within the setting's range, or a choice's name). Returns each setting before and after.",
  "inputSchema": { "type": "object", "properties": {
    "changes": { "type": "array", "minItems": 1, "items": { "type": "object", "properties": {
      "id": { "type": "string" },
      "element": { "type": "integer", "minimum": 1, "maximum": 4 },
      "value": { "type": ["integer", "string"] } }, "required": ["id", "value"] } },
    "description": { "type": "string", "description": "A few words for the undo list (e.g. 'Warmer pad: lower cutoff')" } },
    "required": ["changes"] },
  "annotations": { "readOnlyHint": false, "destructiveHint": false, "idempotentHint": true, "openWorldHint": false }
},
{
  "name": "voice_structure",
  "title": "Change the voice's structure",
  "description": "Structure jobs on the voice being edited (each one undo step): set_mode (mode number 0-10: 0 1FM mono, 1 2FM mono, 2 4FM mono, 3 1FM poly, 4 2FM poly, 5 1WM poly, 6 2WM poly, 7 4WM poly, 8 1FM+1WM, 9 2FM+2WM, 10 drum set; four-element modes only in slots D1-D16), set_algorithm (an FM element's algorithm 1-45: rewires its six operators), init_element (an element back to a plain fresh one), edit_element (which element the controls in Evenkeel's window edit).",
  "inputSchema": { "type": "object", "properties": {
    "action": { "type": "string", "enum": ["set_mode", "set_algorithm", "init_element", "edit_element"] },
    "mode": { "type": "integer", "minimum": 0, "maximum": 10 },
    "element": { "type": "integer", "minimum": 1, "maximum": 4 },
    "algorithm": { "type": "integer", "minimum": 1, "maximum": 45 } },
    "required": ["action"] },
  "annotations": { "readOnlyHint": false, "destructiveHint": false, "openWorldHint": false }
},
{
  "name": "listen",
  "title": "Play a note offline and measure it",
  "description": "Plays one note of the voice being edited offline (silently, the person hears nothing) and measures it: peak and held level, attack time, how far it falls while held, release time, brightness (spectral centroid and the share above 4 kHz) in the attack and while held, the spectrum in octave bands, and movement (level and brightness wobble). Use it before and after changes.",
  "inputSchema": { "type": "object", "properties": {
    "note": { "type": "integer", "minimum": 0, "maximum": 127, "description": "MIDI note (60 = C3, middle C; default 60)" },
    "velocity": { "type": "integer", "minimum": 1, "maximum": 127, "description": "default 100" },
    "seconds": { "type": "number", "minimum": 0.05, "maximum": 10, "description": "How long the key is held (default 1.5)" } } },
  "annotations": { "readOnlyHint": true, "openWorldHint": false }
},
{
  "name": "play",
  "title": "Play a note for the person to hear",
  "description": "Plays notes of the voice being edited out loud, through Evenkeel's keyboard, so the person hears the change. One note, or a chord when notes has several.",
  "inputSchema": { "type": "object", "properties": {
    "notes": { "type": "array", "items": { "type": "integer", "minimum": 0, "maximum": 127 }, "description": "MIDI notes (60 = C3; default [60])" },
    "velocity": { "type": "integer", "minimum": 1, "maximum": 127 },
    "seconds": { "type": "number", "minimum": 0.05, "maximum": 10 } } },
  "annotations": { "readOnlyHint": true, "openWorldHint": false }
},
{
  "name": "undo",
  "title": "Undo",
  "description": "Undoes the last change in Evenkeel (a voice edit, a structure job, a generated song...), the same as its Undo button. Returns what was undone.",
  "inputSchema": { "type": "object", "properties": {} },
  "annotations": { "readOnlyHint": false, "destructiveHint": false, "openWorldHint": false }
},
{
  "name": "redo",
  "title": "Redo",
  "description": "Redoes the last undone change. Returns what was redone.",
  "inputSchema": { "type": "object", "properties": {} },
  "annotations": { "readOnlyHint": false, "destructiveHint": false, "openWorldHint": false }
},
{
  "name": "generate_song",
  "title": "Generate a song",
  "description": "Makes a whole arranged song in a genre with the open disk's voices (drums, bass, chords, pads, lead...), as File > Generate a song does, replacing the song (one undo step). Returns what it made. Genre names: call with genre 'list' to get them.",
  "inputSchema": { "type": "object", "properties": {
    "genre": { "type": "string", "description": "A genre's name (e.g. 'House', 'Synthwave', 'Blues'), or 'list'" },
    "length": { "type": "string", "enum": ["short", "medium", "long"] },
    "tempo": { "type": "integer", "minimum": 0, "maximum": 240, "description": "BPM (0 or absent: the genre's own)" },
    "density": { "type": "integer", "minimum": 0, "maximum": 100 },
    "weirdness": { "type": "integer", "minimum": 0, "maximum": 100 },
    "movement": { "type": "integer", "minimum": 0, "maximum": 100 },
    "expression": { "type": "integer", "minimum": 0, "maximum": 100 },
    "tone": { "type": "integer", "minimum": -50, "maximum": 50, "description": "-50 darker .. 50 brighter" } },
    "required": ["genre"] },
  "annotations": { "readOnlyHint": false, "destructiveHint": true, "openWorldHint": false }
},
{
  "name": "transport",
  "title": "Tempo, play and stop",
  "description": "Sets the tempo and/or starts or stops the song.",
  "inputSchema": { "type": "object", "properties": {
    "tempo": { "type": "number", "minimum": 40, "maximum": 240 },
    "action": { "type": "string", "enum": ["play", "stop"] } } },
  "annotations": { "readOnlyHint": false, "destructiveHint": false, "openWorldHint": false }
},
{
  "name": "reference",
  "title": "How the voice settings work",
  "description": "Reference for sound design in Evenkeel. Topics: 'sound design' (how envelopes, levels, filters, LFOs and FM shape a sound, with recipes), 'algorithms' (the 45 FM algorithms' wiring and carriers), 'modes' (voice modes), 'jobs' (the edit pages and how many settings each has).",
  "inputSchema": { "type": "object", "properties": {
    "topic": { "type": "string", "enum": ["sound design", "algorithms", "modes", "jobs"] } },
    "required": ["topic"] },
  "annotations": { "readOnlyHint": true, "openWorldHint": false }
}
])JSON";
}

} // namespace evkai
