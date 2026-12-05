# evk_capture: recording the original synth

A separate command-line tool, not part of Evenkeel. It records the original synth so its sound can be measured and
Evenkeel's estimates replaced with real numbers. It does almost all of it by itself; you set it up once, answer a few
questions, and come back when it's done.

**Nothing on the synth is overwritten by the tool.** Each test sound is sent to the synth's *edit buffer*, its scratch
copy of the voice you're playing, never to a memory slot. (The collect scripts below do copy presets and cards into
internal memory, because that's the only memory the synth can send; they save yours first and put it back at the end.) The synth's disk drive isn't needed: the tool reads your disk files on the Mac and
sends what it needs over MIDI.

## What it records

| Part | What | About |
| --- | --- | --- |
| Song (optional) | If the synth still has a song in its memory, it plays it (you press Play) and its MIDI output and audio are recorded, to check the timing. | As long as the song |
| Calibration | 458 short test tones: envelope speeds, levels, velocity, LFO speeds and delay, pitch envelope, filters, resonance, detune, fine tuning, volume, portamento, pan, every effect type and reverb times, (`cal2_`) the behaviour measured in the second session, (`fx2_`) the effects session and (`fx3_`) the routing and width session, (`fx4_`) the tremolo session, (`layer_`) the layering session (`drum3_`, `shift_`, `fegrate_`, `fmwarm_`) the outlier session and (`fin_`, `awmdecay_`) the last sound-matching session. | 48 minutes |
| Waves | All 112 preset waves at 12 notes each (every 6 semitones). | 90 minutes |
| Card waves | A waveform card's waves (Drums 1 has 12), the same way. Swap cards and run `./capture.sh --only waves` again for another one; it asks for each card's name. | 1 minute per wave |
| Dumps | Anything the synth sends with its bulk dump job (voices, multis, settings), saved as `.syx` files. A voice card's voices can then be played and recorded too (below). | A few minutes |
| Voices | Every voice of the disk files or voice dumps (`.syx`) you give it, each playing the same short phrase. | 20 minutes per disk |

All of it: about two and a half hours, unattended after the first few minutes.

## Connections

- **MIDI:** the USB-MIDI cable's two plugs into the synth's MIDI IN and MIDI OUT. If nothing arrives, swap them;
  cables label their plugs differently.
- **Audio:** the synth's stereo OUTPUT (L and R) into two inputs of an audio interface. Set the interface's input gain
  to around halfway; the tool checks the level and tells you if it's too hot or too quiet.

## Settings on the synth

- **Voice play mode**, any voice selected.
- In its MIDI settings (Utility mode): **receive channel 1** (or omni), **SysEx / bulk receive on**, **device number 1**
  (or all). Memory protect doesn't matter: only the edit buffer is used.
- For the song part only: it should **send its sequencer and MIDI clock** out.
- Master volume where it normally sits; the effects on the synth's own panel aren't used.

## The cards

**Waveform card** (Drums 1 in the waveform slot): answer **y** when the tool asks whether a waveform card is plugged
in, give its name and how many waves it holds (Drums 1: 12; for another card, its label or manual says). Evenkeel
now plays stand-ins for those waves; these recordings replace them.

**Voice (data) card** in the data slot: its voices are probably the ones made for the waveform card. To get them:

1. Answer **y** to "Catch bulk dumps from the synth". When the tool says DUMP, first send the synth's **internal**
   voices with its bulk dump job, and name that dump `my internal voices backup`. That's your safety copy.
2. If the bulk dump job offers the card's voices, dump them next. If it only dumps internal memory, copy the card's
   voices into internal memory on the synth (its copy or card job), then dump internal again and name it
   `card voices`. This copy replaces the synth's internal voices, which is why step 1 saved them.
3. Say yes when it offers to record how the dumped voices sound.
4. When the whole capture is done, put your own voices back with `./capture.sh --send "<path to my internal voices backup.syx>"`
   (it's in Documents > Evenkeel capture > dumps; drag the file into Terminal for its path). Turn the synth's memory protect
   off first, or it won't take voices into memory.

Evenkeel can also open the dumped voices directly (File > Internal bank > Import voices or multis from a SysEx file),
byte for byte.

**Collecting the rest in one go: `./collect.sh`.** It walks through, one step at a time and with the synth's own
button presses (from its manual): a backup of your voices, the song's memory, recording the song playing, the whole
Preset 2 bank (with its two drum sets), your voice card (its voices and multis, and optionally how they sound), putting your voices back, and the
effects takes again at a level that doesn't clip. It remembers which steps are done, so it can be stopped and run
again; `./collect.sh --again` starts over, `./collect.sh --redo-song` does just the song steps (2 and 3) again, and
`./collect.sh --redo 6 8` repeats any steps. It uses two tool modes you can also run yourself: `./capture.sh --catch
NAME` catches one bulk dump into dumps/NAME.syx (no audio needed) and says what's in it, and `./capture.sh --send
FILE` sends a dump back to the synth.

**The factory presets.** A dump of internal memory while it holds a factory preset bank gives Evenkeel the real
preset voices: File > Preset voices (P1, P2) > Use the synth's own presets from dumps. collect.sh step 4 does
this for P2 and collect2.sh step 2 for P1 (copying each voice into internal memory, then dumping it). The dump also carries the song in memory (its `LM  KSEQ` message, sent
as several blocks) and the 16 multis.

**A voice card.** If the synth's bulk dump job doesn't offer the card itself, copy the card's voices into internal
memory first (the synth's card-to-internal copy job), then catch a dump of internal memory with the tool (`./capture.sh
--only song`, answer y to "Catch bulk dumps", name it after the card), then put your own voices back with
`./capture.sh --send "dump 1.syx"`. In Evenkeel: File > Cards > Insert a voice card, and choose that dump. A card's
contents saved on an SY77 floppy (.T01 ...) work too.

**Drum sets.** In the first capture (0.27) every drum set the tool sent played silent on the synth. Your Preset 2
dump showed why (0.27.7): the manual's drum-set table says 24 common bytes are sent as zeros, but the synth sends
their values. Evenkeel now writes every voice in your dumps byte for byte as the synth does, drum sets included.

## Running it

1. Unzip the Evenkeel folder (this one) and open Terminal in it, or type `cd ` and drag the folder into Terminal.
2. Run `./capture.sh`. The first time, it builds the tool (a few minutes).
3. macOS asks whether Terminal may use the microphone: **allow** it. That's how any program reads an audio input.
   (If you said no: System Settings > Privacy & Security > Microphone, turn on Terminal.)
4. Answer its questions: is a waveform card plugged in, whether to catch bulk dumps, which disk files to play voices from (drag them into the Terminal
   window; a few voices use the synth's own pan memories or tunings, and the tool marks those), whether to record a song,
   and which audio input, inputs and MIDI ports to use. Return takes the suggested answer.
5. **Song (if you said yes):** put the synth in Song mode, type a name for the song, then press **Play** on the synth. It
   stops when the song does. Then it asks you to put the synth back in Voice play mode.
6. **The check:** it sends a silent test voice and a loud one. If the silent one sounds, the synth isn't taking the
   test voices (check SysEx receive and device number); if nothing arrives, check the audio and MIDI cables. It also
   checks the level.
7. Then it runs on its own and prints how long is left. Leave it alone (and don't play the synth) until it says Done.

If it's interrupted, run `./capture.sh` again: takes already recorded are kept and it carries on.

## What to upload

Everything lands in **Documents > Evenkeel capture**, and Finder opens there at the end. Upload the zip files:
`song.zip`, `calibration.zip`, `waves part 1 of N.zip` ..., `waves card Drums 1.zip`, `dumps.zip`, and one `voices <name>.zip` per disk or dump. Each is at most
about 90 MB. The folders beside them hold the same recordings unzipped (FLAC audio), plus `manifest.json`, which
says exactly what each take sent to the synth.

## The second collecting session (collect2.sh)

`./collect2.sh` collects what Evenkeel still had to guess at. Nine steps, each skippable and remembered:

1. a backup of your own memory (voices, multis, pans, micro tunings);
2. Preset 1, all 64 voices (copied into internal memory one by one [p.85], then dumped);
3. the 16 preset multis [p.158];
4. and 5. all 64 preset pan memories, in two halves of 32 (the synth has 32 internal pans) [p.96-97];
6. 18 preset micro tunings in nine pairs: the ones Evenkeel guesses (P-52 to 64) and five it knows, as checks [p.106-108];
7. (optional, about 25 minutes, hands-free) the tool playing and recording every Preset 1 voice;
8. (about 4 minutes, hands-free) 39 test takes for engine behaviour Evenkeel still guesses: rate velocity at full
   sensitivity, filter velocity, the filter LFO's depth, the sample pitch envelope's ranges, the pitch envelope's
   velocity switch, pan by note and by velocity, the sub LFO's delay and decay, voice volume, the mod wheel on cutoff,
   key scaling between breakpoints (operator, sample and filter), and drum keys let go on a looping wave;
9. your own memory put back.

Steps 1-6 and 9 need only MIDI; 7 and 8 record, so connect the audio as before and leave the input gain where it was.
In Evenkeel, choose all the step 2-6 dumps at once in File > Preset voices > Use the synth's own presets from dumps
(the Preset 1 voices, the pans and the micro tunings; each pan and tuning is recognised by its name, so it doesn't
matter which internal slots they were dumped from), and `preset multis.syx` in File > Internal bank > Import voices or
multis. If a pan copy in steps 4-5 went to the wrong slot, copy the missing preset into I-1, dump the pans again
(`./capture.sh --catch "preset pan 33"`) and add that file too.
About an hour of button presses and half an hour of recording. Upload `dumps.zip`, `voices_preset_1.zip` and
`calibration.zip` at the end. The cards are already collected (the voice card in collect.sh step 5, the Drums 1 waves
in the first capture). Step 8 alone: `./capture.sh --only calibration --takes cal2_`.

## Options

- `./capture.sh --only song,calibration` runs just those parts (song, calibration, waves, voices).
- `./capture.sh --only calibration --takes filter_egc_,fx_revtime_` records only the takes whose names start with
  those (here the 18 added in 0.27.8-0.27.9: reverb times inside their range, and the filter envelope under envelope
  control; about 3 minutes, synth in voice play mode). The manifest keeps the earlier takes; upload `calibration.zip`
  after. `--takes cal2_` records the 39 takes of the second session (collect2.sh step 8).
- `./capture.sh --only calibration --takes fx2_` is **the effects session** (0.27.17): 105 takes, about 11 minutes,
  synth in voice play mode, audio connected as before. Every reverb-section type at two settings inside its ranges
  on a 30 ms noise burst, the distortion types with a sine at five levels, and chorus, flanger, ensemble and tremolo
  at three depths and two speeds. Everything is wet only (the test voice plays on output group 1 alone). Upload
  `calibration.zip` after. The distortion takes are the loudest of all; if the tool warns about clipping, turn the
  input gain down a little and run the same command again (takes already recorded are kept, so delete the clipped
  ones first: they're the files named `fx2_dist_...` in Documents > Evenkeel capture > calibration).
- `./capture.sh --only calibration --takes fx3_` is **the routing and width session** (0.27.21): 27 takes, about 2
  minutes, synth in voice play mode, audio connected as before. It shows how each effect mode routes output groups
  1 and 2 (a tremolo and an echo mark the paths), whether group 2 reaches the main outputs, and how wide chorus and
  ensemble make a full-range sound. Upload `calibration.zip` after.
- `./capture.sh --only calibration --takes fx4_` is **the tremolo session** (0.27.23): 12 takes, about 1 minute. The
  tremolo effect at five speeds on the same sound, on a sine, at half depth and at two phase settings, plus the sounds
  alone for reference. Upload `calibration.zip` after.
- `./capture.sh --only calibration --takes layer_` is **the layering session** (0.27.25): 9 takes, about 1 minute.
  One element against two identical ones, and two detuned a step either way (sample and FM elements), and a copy of
  Sync Bass's four elements with the effects off: whether the synth's identical elements add up in step and how
  detuned copies start. Upload `calibration.zip` after.
- `./capture.sh --only calibration,voices --takes drum3_,shift_,fegrate_,fmwarm_,solo` is **the outlier session**
  (0.27.30): about 10 minutes, synth in voice play mode, audio connected as before. When it asks for disk files, drag
  in your two preset dumps (`preset 1.syx` and `preset 2.syx`, in the dumps folder collect2.sh made), then press Return.
  - `drum3_` (10 takes): each looping drum wave alone on a drum key, let go after 0.15, 1 and 3 s, and the OhAttack
    one-shot at two shifts: whether the drum fades come from the wave or from letting go of the key.
  - `shift_` (9 takes): level, filter and envelope-rate key scaling with and without an element note shift: whether
    scaling follows the key you press or the note the element plays.
  - `fegrate_` (3 takes): the filter envelope closing at three rates: how fast filter envelopes really move.
  - `fmwarm_` (11 takes): one operator brightening another at several levels, a high-ratio modulator and operator
    feedback: how bright FM gets, and the synth's own top end.
  - `solo` (21 takes): the remaining outlier voices (Celesta, Pipe Organ, SingleCoil, Syren Song, Keytar, Ravi Clavi,
    FingerBass, Bop Organ, Wet Clavi, DigiSwpBrs) with each element played alone, so the wrong one shows.
  Upload `calibration.zip`, `voices preset 1.zip` and `voices preset 2.zip` after.
- `./capture.sh --only calibration,voices --takes fin_,awmdecay_,hold,vel` is **the last sound-matching session**
  (0.27.33): about 6 minutes. Drag in `preset 1.syx` and `preset 2.syx` when it asks.
  - `fin_rev_` (8 takes): effect balance at 0-100, level 50, and stereo mix on: how the voices' own effect settings mix.
  - `fin_feg64_` (2) and `fin_fegvel` (1): the filter envelope at moderate levels, and how "envelope + velocity" scales it.
  - `fin_drumpitch_` (2): all 112 preset waves on drum keys, to see which sound away from C3 there.
  - `awmdecay_` (5): a sample element fading at five decay rates, held 6 s (never measured).
  - `hold` (8): GrandPiano, Dyno E.Pno, Folk 1 Gtr, Folk 2 Gtr, SingleCoil, Gut Guitar, JazzGuitar and Harp, middle C
    held 6 s.
  - `vel` (8): GrandPiano, Dyno E.Pno, Anna Brass, Star Brass, TightClavi, Folk 2 Gtr, Mini Bass and Pick Bass, middle
    C at velocities 20, 50, 80, 110 and 127.
  Upload `calibration.zip`, `voices preset 1.zip` and `voices preset 2.zip` after.
- `./capture.sh --notes octave` records the waves every octave instead of every 6 semitones (about half the time).
- `./capture.sh --list` lists the audio and MIDI devices it can see.
- `./capture.sh --send FILE.syx` sends a SysEx file to the synth (to put a backup dump back) and stops.
- `build/.../evk_capture --dry-run DIR` needs no synth: Evenkeel's own engine plays every take instead (a check of
  the plan, and Evenkeel's side of the comparison). With it: `--disk FILE` (voices to play), `--waves DIR` (a sample
  folder), `--card NAME:N` and `--preset-data DIR` (a folder of preset pan and micro tuning dumps, so preset voices
  play with the synth's own).
- `./capture.sh --monitor` finds what isn't connected: a live level meter while you play the synth, then test notes
  from the Mac on channel 1 and on all channels, then a silent SysEx test voice. It says which link is missing.

## If the check says nothing arrived

Run `./capture.sh --monitor` and follow what it says. The capture also stops by itself (and deletes those takes)
if five takes in a row come back silent, so it never records silence for hours.

## For the comparison (on the Evenkeel side)

`tools/analysis/compare.py` measures the recordings against Evenkeel playing the same takes (`evk_capture --dry-run`
with the same disk files): envelope times, levels, velocity, LFO and vibrato rates, pitch envelope, detune, fine
tuning, filter cutoff and resonance, volume, portamento, pan, effect decay, and each voice's level, brightness and
release (brightness is power-weighted, over the part of each note within 30 dB of its loudest, so a note that dies
away isn't measured on the recording's hiss). It writes `report.md` and `metrics.csv`. `--selfcheck DIR` checks the measurements against the values
Evenkeel states for its own renders (LFO rates within 3%, filter cutoffs within 5% where a take can show them).

