# SY77 open engine: design note (v0.1)

Goal: an engine of our own that loads the `.T0x` disk images and reproduces the SY77's sound as closely as we can verify. Clean-room: built from the owner's manual, the MIDI data format, the service manual, and measurements. No Yamaha samples ship with it; ROM/card data is user-supplied.

## 1. Layers

| Layer | Status | Notes |
|---|---|---|
| Data (disk image to voices, multis, drum sets, tunings, songs) | done | `sy77parse.py`, `seq2mid.py`; verified against the manual's ranges and, for voices, against a second reader (voice data round-trips exactly) |
| FM engine (FM) | design | six operators, routing, EGs, LFOs, pitch EG, two filters |
| Sample engine (WM2) | design | needs wave data (preset ROM + cards) the disks do not contain |
| Effects | design | two effect blocks per voice/multi |
| Multi / voice management | design | 16 parts, allocation, controllers, tunings, pan tables |
| Plugin shell | later | C++ core library plus VST3/AU wrapper; also an offline renderer for tests |

Plan: prototype in Python/numpy (fast to change, easy to inspect), then port the proven core to C++.

## 2. FM: what the manual and data tell us

Documented (manual, MIDI format):
- Six operators per element; 45 algorithms plus a "free" algorithm (number 127, MIDI only).
- Each operator has two inputs (in1, in2), each with an input level 0-7 (stored as SHIFT0/SHIFT1), an output level 0-127, a waveform 1-16, ratio or fixed frequency (coarse/fine), detune (steps of 1.171875 cents), phase sync with initial phase 0-127.
- Three feedback sources (FB1-3) can be sent to any operator with a free input; noise and the WM element's output can also feed operator inputs.
- Operator EG: initial level L0, key-on segments (R1,L1)...(R4,L4), key-off (RR1,RL1),(RR2,RL2). Hold time HT delays the start (displayed 63-HT). Segment loop point SLP: after L4, with SLP=S1 the EG loops L4->L1->L2->L3->L4..., S2 loops L2.., S3 loops L3-L4, S4 holds at L4. Rate scaling RS -7..+7. Velocity can alter R1 (rate velocity).
- Output level scaling by four break points with offsets, then velocity sensitivity -7..+7, AM sensitivity 0-7, PM sensitivity 0-7.
- Main LFO (6 waves, speed 0-99, delay, depth for amp/pitch/filter), Sub LFO (pitch only), pitch EG.
- Two filters per element: type (EG, LFO, EG-VA), mode (thru, LPF, HPF), cutoff, resonance, envelope, level scaling.
- Carrier output levels are automatically adjusted by the number of carriers.

Decoded from the disk (consistent with what the manual says):
- Routing is stored per operator: input-0 source, input-1 source (codes 0-10), output destination (0-3), accumulator selects for each input, and input shifts. Codes seen: 0 off, 1 "from an operator/accumulator", 6/7/8 FB1/FB2/FB3, and others (2, 9, 10) that are probably WM, noise and others.
- Working hypothesis: three accumulators exist. An operator whose destination is 1, 2 or 3 writes into that accumulator, and the feedback source shown for FB1/FB2/FB3 is the operator that writes into accumulator 1/2/3. This matched the two algorithms I could check against (Les Anges, algorithm 42; Afro 2, algorithm 30). It is not yet confirmed for the rest.

Not documented, must be found:
1. ~~The wiring of all 45 algorithms~~ Done (0.19): 25 read from the disk bytes, the other 20 wired from Yamaha's algorithm chart (reference/SY77_algorithm_chart.pdf); all 45 checked against the chart by tools/alg_test.
2. The 16 operator waveforms (the manual gives harmonic descriptions only: e.g. wave 5 has the 2nd harmonic and all odd ones).
3. EG rate and level curves (how rate 0-63 maps to time; how level 0-63 maps to amplitude).
4. How output level, input level (shift), velocity and scaling combine and where they saturate.
5. LFO speed tables and delay times; filter response curves; noise generator character.
6. Effects algorithms.
7. Internal sample rate, bit depth, interpolation and aliasing behaviour.

## 3. WM2
- Preset ROM waves: 112 sounds; data not on disk; names known.
- Card waves: the HIGHSIDE/EVENKEEL disks use waves 1-12 of card ID 2 (Multi Kit, RCMFlrTom). Other disks use none.
- Each WM element: wave, frequency mode, pitch EG, LFO, two filters, amplitude EG, level scaling, velocity switches.

## 4. Testing strategy
- No recordings of the songs exist, so ground truth has to come from hardware measurement.
- One planned session, scripted by us: single-operator waveform captures, EG timing sweeps, level-curve ramps, filter sweeps, LFO captures, algorithm spot-checks, effect impulse responses. Fit the engine to those.
- Until then every guess is flagged in code (`# GUESS:`) and listed in a table so we know what to measure.
- Secondary checks: internal consistency, spec ranges, listening.

## 5. Milestones
1. Core data model and FM voice renderer (single note, offline, WAV out). Blocked only on the algorithm routing semantics and the waveform shapes.
2. Full multi-voice FM playback of the songs from the MIDI files.
3. WM2 playback with user-supplied wave data.
4. Effects.
5. C++ port, plugin shell, UI.
6. Calibration against hardware measurements.

## 6. Open questions for the owner
- ~~Chart of the 45 algorithms~~ Found: Yamaha's "FM Element Edit Reference" sheet (reference/SY77_algorithm_chart.pdf).
- Which waveform cards exist (labels)?
- Is a single scripted hardware session acceptable, and would a floppy-drive fix come first?
