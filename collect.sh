#!/bin/bash
# Walks you through collecting everything else Evenkeel needs from the SY77, one step at a time:
# your song (played and recorded, and its memory), the whole Preset 2 bank, your voice card, the effects takes again at
# a level that doesn't clip, then puts your own voices back. Same setup as the first capture: the U6MIDI Pro on the
# synth's MIDI IN and OUT, the synth's outputs into the USB audio interface, headphones on the interface.
#
#   ./collect.sh            start (or carry on where you stopped: finished steps are remembered)
#   ./collect.sh --again    start over from step 1
#   ./collect.sh --redo-song    do the song steps (2 and 3) again, keeping the rest
#   ./collect.sh --redo 6 8     do just those steps again (any of 1-8), keeping the rest
#
# Synth procedures are from the SY77 owner's manual (page numbers in brackets).
set -uo pipefail
cd "$(dirname "$0")"

OUT="$HOME/Documents/Evenkeel capture"
DUMPS="$OUT/dumps"
DONE="$OUT/collect-progress.txt"
mkdir -p "$OUT"
[ "${1:-}" = "--again" ] && rm -f "$DONE"
touch "$DONE"
STEPNAMES=(x backup songdump songplay preset2 card sounds restore refx)
forget() { grep -vx "$1" "$DONE" > "$DONE.tmp"; mv "$DONE.tmp" "$DONE"; }
if [ "${1:-}" = "--redo-song" ]; then forget songdump; forget songplay; fi
if [ "${1:-}" = "--redo" ]; then
    shift
    for n in "$@"; do
        if [[ "$n" =~ ^[1-8]$ ]]; then forget "${STEPNAMES[$n]}"; else echo "--redo takes step numbers 1-8 (not $n)"; exit 1; fi
    done
fi

bold=$(tput bold 2>/dev/null || true); dim=$(tput dim 2>/dev/null || true); off=$(tput sgr0 2>/dev/null || true)
say()   { printf '%s\n' "$*"; }
head2() { printf '\n%s==== %s ====%s\n' "$bold" "$*" "$off"; }
synth() { printf '  %s>%s %s\n' "$bold" "$off" "$*"; }      # something to do on the synth
note()  { printf '  %s%s%s\n' "$dim" "$*" "$off"; }
wait_return() { local m="${1:-}"; [ -n "$m" ] || m="Press Return when that is done."; read -r -p "  $m " _; }
done_step() { grep -qx "$1" "$DONE"; }
mark()  { echo "$1" >> "$DONE"; }
# ask whether to do a step now: Return = yes, s = skip for now
want()  {
    local ans
    read -r -p "  Do this step now? [Return = yes, s = skip for now]: " ans
    [ "$ans" != "s" ] && [ "$ans" != "S" ]
}
catch_dump() {   # catch_dump "name": runs the tool to catch one bulk dump into dumps/name.syx
    note "(When it asks for the MIDI input, choose the U6MIDI Pro port the synth's MIDI OUT is on, as before: Return for 1.)"
    ./capture.sh --catch "$1"
}

head2 "Evenkeel: collecting from the SY77"
say "This takes one to two hours, most of it the tool playing and recording by itself. Every step can be"
say "skipped and done later: run ./collect.sh again and it carries on. Nothing here changes the synth for good: your"
say "own voices are saved first (step 1) and put back at the end (step 7)."
say ""
say "Before you start:"
synth "The synth's MIDI IN and OUT are on the U6MIDI Pro, its outputs go into the USB audio interface (as last time)."
synth "Insert your voice card in the DATA slot and the Drums 1 card in the WAVE slot."
synth "Press UTILITY, then go to the MIDI utility page (JUMP #806) [p.221]:"
synth "  Device number: 1 (or all)   (\"off\" stops bulk dumps both ways)"
synth "  Bulk protect: off           (so the synth can take your voices back in step 7) [p.222]"
wait_return "Press Return when the synth is set up."

# ---------------------------------------------------------------------------------------------------------------
head2 "Step 1 of 8: save your own voices first (a backup)"
if done_step backup; then say "  Done already."; elif want; then
    say "  Everything below copies other voices into the synth's internal memory, so first a copy of what's there now."
    synth "Press UTILITY, go to the MIDI utility, job 03 Bulk Dump (JUMP #809) [p.223]."
    synth "Choose 01 Voice & Mlt (internal voices, multis, pans and micro tunings)."
    synth "Don't press Go yet: the next screen here starts listening first."
    if catch_dump "backup before collecting"; then
        say ""
        say "  The tool said how many voices and multis arrived: 64 voices and 16 multis is right."
        mark backup
    fi
fi

# ---------------------------------------------------------------------------------------------------------------
head2 "Step 2 of 8: put a song into the synth (no disk drive needed), and read it back"
if done_step songdump; then say "  Done already."; elif want; then
    say "  The synth's drive doesn't work, so the tool sends a disk file's song straight into its memory over MIDI,"
    say "  with the disk's 64 voices and 16 multis (so the song plays with its own sounds), as loading the disk would."
    say "  Then the synth sends its song memory back: if what comes back matches what went in, Evenkeel can put any"
    say "  song on the synth this way."
    note "(The disk's drum sets may still play silent: the Preset 2 step is there to fix that.)"
    note "(This replaces the internal voices and multis, and the synth's songs; step 7 puts your voices back.)"
    read -r -p "  Drag the disk file (.T01 ...) with the song into this window, then press Return: " DISKFILE
    DISKFILE=$(printf '%s' "$DISKFILE" | sed -e "s/^[[:space:]]*//" -e "s/[[:space:]]*$//" -e "s/^'//" -e "s/'$//" -e 's/\\ / /g')
    if [ ! -f "$DISKFILE" ]; then
        say "  Can't find that file. Run ./collect.sh again to try once more."
    else
        synth "Check UTILITY > MIDI utility: Bulk protect off [p.222]. Press SONG (song play mode); stop the sequencer."
        wait_return "Press Return to send it (it takes up to a minute)."
        note "(When it asks for the MIDI output, choose the port on the synth's MIDI IN: Return for 1.)"
        if ./capture.sh --send-disk "$DISKFILE"; then
            echo "$DISKFILE" > "$OUT/song-disk.txt"
            synth "Check the synth: SONG mode now lists the disk's song(s) [p.172]."
            wait_return "Press Return when you've looked."
            say ""
            say "  Now the song memory back out:"
            synth "UTILITY > MIDI utility > 03 Bulk Dump (JUMP #809): choose 09 Seq All (all sequencer data) [p.223]."
            synth "Press Go (F8) once the tool says it's listening."
            catch_dump "song memory" && mark songdump
        fi
    fi
fi

# ---------------------------------------------------------------------------------------------------------------
head2 "Step 3 of 8: record the song playing"
if done_step songplay; then say "  Done already."; elif want; then
    say "  The synth plays the song while the tool records its audio and every MIDI note it sends, to check Evenkeel's"
    say "  playback timing and balance against it. It takes as long as the song."
    say "  When the tool asks:"
    note "  'Does the synth still have a song in its memory to record'  -> y"
    note "  'Catch bulk dumps'                                          -> n"
    note "  audio input / inputs / MIDI output / MIDI input              -> the same as last time (Return)"
    note "  'Type a name for it'  -> the song's name, Return, then press RUN on the synth [p.172-173]"
    note "  'Another song?'       -> n (or y, for another song in memory)"
    synth "Press SONG (song play mode) and choose the song, but don't press RUN until the tool asks."
    wait_return "Press Return to start the tool."
    ./capture.sh --only song && mark songplay
fi

# ---------------------------------------------------------------------------------------------------------------
head2 "Step 4 of 8: the Preset 2 bank (all 64 voices, with its two drum sets)"
# P2's names in order, from the owner's manual's preset list
P2NAMES=("SaxSection" "Folk 2 Gtr" "Humbucker" "SingleCoil" "12stGuitar" "Guit Guitar" "Mute E.Gtr" "JazzGuitar" "Pick Bass" "Fretless B" "FingerBass" "Syn Bass" "Plastic Bs" "Mini Bass" "Boppa Bass" "BreathBass" "Violin" "Pizzicato" "Contrabass" "Air Cello" "SilkString" "Obie Strgs" "SizleStrgs" "Ah Choir" "Spirits" "Chor Meist" "Vibes" "Marimba" "Pluck Echo" "Bah Mallet" "Oz Hammer" "Ice Chime" "Shamisen" "Koto" "Sitar" "Steel Drum" "Harp" "Accordion" "Harmonica" "Harpomatic" "Ravi Clavi" "Forest" "Satin Bell" "Mr.Lucky" "Mini Lead!" "Keytar" "SoloFlight" "Wayfarer" "Brass Orch" "Millenium!" "Catharsis" "MethylMist" "Voyager" "Inferno" "Valkyrie" "Syren Song" "Anna Sweep" "SyncanSyn" "AnnaPad" "Gosh!" "Debonair" "HiddenRing" "Drum 1" "Drum 2")
if done_step preset2; then say "  Done already."; elif want; then
    say "  The synth can't send its presets, only its internal memory, so each P2 voice is copied into the internal slot"
    say "  of the same name (P2 A1 into INTERNAL A1 ...), then all 64 go out in one dump. Evenkeel then plays the real"
    say "  P2 voices instead of stand-ins, and it shows how the synth lays out a drum set (the last two are drum sets;"
    say "  Evenkeel's played silent on the synth). About 10-15 minutes of button presses."
    say ""
    say "  Every copy is the same [p.83-84]:"
    synth "Press VOICE (voice play mode), then PRESET 2, the bank button, the number button: that voice plays."
    synth "Press COPY, then INTERNAL, the same bank button and number button, and confirm as the display asks."
    note  "(This replaces the internal voices; step 7 puts your own back.)"
    read -r -p "  All 64 (Return), or only the two drum sets, D15 and D16, if you're short of time (d)? " which
    if [ "$which" = "d" ] || [ "$which" = "D" ]; then
        synth "PRESET 2 D15  ${P2NAMES[62]}   ->  INTERNAL D15"
        synth "PRESET 2 D16  ${P2NAMES[63]}   ->  INTERNAL D16"
        wait_return "Press Return when both are copied."
        name="drum sets"
    else
        for b in 0 1 2 3; do
            L=$(printf "\\$(printf '%03o' $((65 + b)))")
            say ""
            say "  Bank $L:"
            for n in $(seq 1 16); do
                k=$((b * 16 + n - 1))
                printf '    [ ] PRESET 2 %s%-2s  %-12s ->  INTERNAL %s%s\n' "$L" "$n" "${P2NAMES[$k]}" "$L" "$n"
            done
            wait_return "Press Return when bank $L's 16 are copied."
        done
        synth "(Check two at random: INTERNAL B1 says Violin, D16 says Drum 2.)"
        name="preset 2"
    fi
    synth "UTILITY > MIDI utility > 03 Bulk Dump (JUMP #809): choose 05 64 voices [p.223]. Go once the tool listens."
    if catch_dump "$name"; then
        echo "$name" > "$OUT/preset2-name.txt"
        mark preset2
        [ "$name" = "preset 2" ] && note "In Evenkeel: File > Preset voices > Use the synth's own preset voices, and choose dumps/preset 2.syx."
    fi
fi

# ---------------------------------------------------------------------------------------------------------------
head2 "Step 5 of 8: your voice card"
if done_step card; then say "  Done already."; elif want; then
    say "  The synth can only send its internal memory, so the card goes into internal memory first, then out."
    synth "Check the voice card is in the DATA slot."
    synth "Press UTILITY, go to the Card utility, job 2 Load From Card [p.226]. Choose \"multi&voice\" (the card's"
    synth "voices and multis, with its pans and micro tunings; not \"synth all\", which would also load the card's"
    synth "setup and could change the MIDI settings). Press Go (F8), then YES."
    note  "(This replaces the internal memory with the card's: your own voices come back in step 7.)"
    wait_return "Press Return when the synth has loaded the card."
    synth "UTILITY > MIDI utility > 03 Bulk Dump (JUMP #809): choose 01 Voice & Mlt [p.223]. Go once the tool listens."
    read -r -p "  The card's name (as on its label; Return for 'voice card'): " CARDNAME
    CARDNAME=${CARDNAME:-voice card}
    if catch_dump "$CARDNAME"; then echo "$CARDNAME" > "$OUT/card-name.txt"; mark card; fi
fi

# ---------------------------------------------------------------------------------------------------------------
head2 "Step 6 of 8: how the card's and P2's voices sound (optional, hands-free, about 25 minutes a bank)"
if done_step sounds; then say "  Done already."; elif [ ! -f "$OUT/card-name.txt" ] && [ ! -f "$OUT/preset2-name.txt" ]; then
    say "  (Needs step 4 or 5 first.)"
elif want; then
    say "  The tool plays each voice from those dumps (it sends them itself) and records it, so Evenkeel can be checked"
    say "  against the real sound, as with the COREA voices and your P1 voices."
    say "  When the tool asks:"
    note "  'drag one or more disk files'  -> drag in these two .syx files (not a disk file), then Return:"
    [ -f "$OUT/card-name.txt" ] && note "        $DUMPS/$(cat "$OUT/card-name.txt").syx"
    [ -f "$OUT/preset2-name.txt" ] && [ "$(cat "$OUT/preset2-name.txt")" = "preset 2" ] && note "        $DUMPS/preset 2.syx"
    note "  'Catch bulk dumps'             -> n"
    note "  the devices                    -> the same as last time"
    synth "Press VOICE (voice play mode), any voice."
    wait_return "Press Return to start the tool."
    ./capture.sh --only voices && mark sounds
fi

# ---------------------------------------------------------------------------------------------------------------
head2 "Step 7 of 8: put your own voices back"
if done_step restore; then say "  Done already."; elif [ ! -f "$DUMPS/backup before collecting.syx" ]; then
    say "  (There's no backup from step 1 here, so there's nothing to put back.)"
elif want; then
    synth "Check UTILITY > MIDI utility: Bulk protect off, Device number 1 or all [p.221-222]."
    synth "Press VOICE (voice play mode)."
    note  "(When it asks for the MIDI output, choose the port on the synth's MIDI IN: Return for 1.)"
    ./capture.sh --send "$DUMPS/backup before collecting.syx" || say "  (The tool stopped: check the MIDI output, then run ./collect.sh again.)"
    synth "Check on the synth: INTERNAL A1 is your voice again (GrandPiano, if you never changed it)."
    wait_return "Press Return if it is. (If not: run ./collect.sh again and repeat this step.)"
    mark restore
fi

# ---------------------------------------------------------------------------------------------------------------
head2 "Step 8 of 8: the effects takes again, 12 dB quieter (about 12 minutes, hands-free)"
if done_step refx; then say "  Done already."; elif want; then
    say "  50 takes from the first capture clipped (every reverb type, the chorus/flanger types, the detune and"
    say "  velocity tests). Evenkeel now plays them at voice volume 64, which doesn't clip. Leave the interface's gain"
    say "  where it was: the rest of the first capture stays as it is, and the tool records only these 50 again."
    CAL="$OUT/calibration"
    n=0
    for f in "$CAL"/fx_rev_*.flac "$CAL"/fx_mod_*.flac "$CAL"/detune_*.flac "$CAL"/fm_velocity_sens*.flac; do
        [ -f "$f" ] && { mkdir -p "$OUT/calibration (first try, clipped)"; mv "$f" "$OUT/calibration (first try, clipped)/"; n=$((n+1)); }
    done
    note "(Moved $n old takes aside, into \"calibration (first try, clipped)\".)"
    say "  When the tool asks:"
    note "  'Catch bulk dumps'  -> n"
    note "  the devices         -> the same as last time"
    synth "Press VOICE (voice play mode), any voice. The Drums 1 card can stay in."
    wait_return "Press Return to start the tool."
    ./capture.sh --only calibration && mark refx
fi

# ---------------------------------------------------------------------------------------------------------------
head2 "All done: what to upload"
say "  In $OUT (opening it now):"
say "    dumps.zip                              (the backup, the song memory, Preset 2, the card)"
[ -f "$OUT/song.zip" ] && say "    song.zip                               (the song, audio and MIDI)"
ls "$OUT"/voices*.zip >/dev/null 2>&1 && say "    voices ... .zip                        (the card's voices playing; the newest one)"
ls "$OUT"/calibration*.zip >/dev/null 2>&1 && say "    calibration ... .zip                   (all its parts)"
say "    manifest.json                          (what every recording is)"
say "    collect-progress.txt                   (which steps were done)"
say ""
say "  Steps you skipped are still there: run ./collect.sh again."
say "  (The synth keeps the song from step 2 in its memory; it doesn't hurt anything.)"
command -v open >/dev/null 2>&1 && open "$OUT"
exit 0
