# Evenkeel

**Evenkeel** is a software synthesizer and workstation that reads voice, multi, and song data directly from Yamaha SY77 disk files (`ALL` `.T01` and `Synth All` `.J01`). It runs as a standalone app (macOS and Windows), Audio Unit (Logic, GarageBand), and VST3 (Ableton Live, FL Studio, Reaper, Cubase, Bitwig).

*Note: Evenkeel is an independent project and is not affiliated with or endorsed by Yamaha. No Yamaha ROM samples or factory voices are included.*

**Current Version:** 0.28.2

---

## Core Features

### Synthesis & Sound Engine
* **Full Voice Architecture**: Plays FM elements, sample (WM) elements, and drum sets through the original signal path—including main/sub LFOs, pitch envelopes, dual 12 dB/octave filters, dynamic panning, and 4-unit effect routing.
* **Hardware-Calibrated Sound**: Envelopes, level scaling, filter curves, resonance, LFO speeds, and effect tails have been measured and tuned against recordings of the hardware.
* **Built-in Wave ROM & Bank**: Includes Evenkeel’s own synthesized 112-wave ROM (plus 12 Drums 1 card waves) and an original 64-voice internal bank so you can play immediately without external files.
* **Custom Samples & Hardware Dumps**: Load folders of your own WAV samples, import SysEx dumps (`.syx`) for the factory P1/P2 banks, preset pans, and micro-tunings, or insert virtual voice cards.
* **Model Engines**: Eight small synths—**Pluck** (plucked string), **Tonewheel** (drawbar organ or flue pipes), **Modal** (struck bars, bells, glass, drums, plates), **Scanned** (a ring of masses read as a wave), **Formant** (sung vowels), **Analog** (two band-limited oscillators with sync, sub, PWM and drift), **Morph** (a blend of two single cycles, swept over time) and **Drum** (synthesized kick, snare, tom, hats, clap, rim, cowbell)—can stand in for any FM operator's sine, as a carrier or a modulator, or for a sample element's wave. Each has its own page on the **Models** tab, with a picture of what it's doing and ready-made starting points. Modulators move Tonewheel, Scanned and Formant in time and drive Pluck and Modal like a bow. They are the same engines as Evenkeel FM1's.
* **Beyond Hardware Limits**: Expand any voice to four elements regardless of its memory slot, or switch on **Original only** mode to bypass all modern additions and hear the exact hardware behavior.

### Modern Modulation & Perform
* **Mod Matrix**: Eight modulation routes per voice with selectable curves (linear, exponential, logarithmic, S-curve, stepped) and lag smoothing.
* **Perform Tab & Custom Panel**: Features four macro knobs and an XY pad, plus a customizable **Panel** where you can build up to 16 controls, LFOs, random drifts, envelope followers, step sequencers, and 8 recallable scenes.
* **6-Bus FX Rack**: Six stereo send/insert buses (up to 3 effects per chain) featuring **Space** (algorithmic reverb), **Echo** (multi-mode character delay), **Chorus**, **Flanger**, **Phaser**, and **Compressor**, driven by dedicated FX LFOs and step lanes.

### Sequencer, Song Blocks & Clockwork
* **Block-Based Song Arrangement**: Disk songs open as linked clips arranged under named sections (Intro, Verse, Chorus). Includes a piano roll, step grid, event list, and automation lanes.
* **Generative & Expressive Sequencing**: Add per-note **Chance** (probability), **Ratchets** (subdivided repeats), **Play Conditions** (e.g., play every 4th pass), **Parameter Locks**, and phrase-aware **Humanize**.
* **Clockwork (8 Self-Playing Sequencers)**: Generate rhythms and melodies live using **Rhythm Lanes** (Euclidean & drawn polymeters), **Turing Machine**, **Grids** (XY drum map), **Bouncing Ball**, **Phasing**, **Cellular** (1D automata & Game of Life), **Markov Melody**, and **Metamorph**.
* **Song Generator**: Generate complete multi-track arrangements across 51 genres—complete with voices, drum grooves, automation, FX, and mastering—or mutate individual parts.

### Mixing, Mastering & Hardware Sync
* **16-Part Mixer & Master Strip**: Includes per-part compressors with sidechaining, send knobs, level meters, and a full mastering chain (EQ, compressor, tape/tube saturation, stereo width/mono bass, true-peak limiter, EBU R128 loudness metering, and loudness-matched A/B reference track comparison).
* **Export to DAW**: Export full mixes, dry/wet audio stems, multi-track MIDI, SysEx voices, SFZ/DecentSampler instruments, or `.dawproject` files.
* **Live Hardware Sync**: Enable **Send to the SY77** to mirror voice edits in real time to a connected SY77's edit buffer, play multi parts over MIDI, or dump banks/songs directly into the hardware.

### AI Assistant Integration
* **MCP Extension (`Evenkeel.mcpb`)**: Connect local AI assistants like Claude Desktop to Evenkeel (`Display > Allow AI assistants`) to design patches, tweak parameters, generate songs, and measure audio output using plain language.

---

## Interface Overview

| Tab / Area | Purpose |
| :--- | :--- |
| **Top Bar** | Transport controls (Rewind, Play/Stop, Record, Loop), position/tempo display, **Original only** toggle, and stereo master meter. |
| **Voice** | Signal-flow diagram, mini algorithm chart, and quick-edit cards for LFOs, pitch envelope, operators, and filters. |
| **Edit** | Complete 1:1 parameter editor organized by Voice, Element/Drum Key, Effects, and Modulation (Mod Matrix, Tempo LFOs, Step Lanes). |
| **Models** | The eight model engines, a tab each: put one on any operator or sample element of the selected voice and shape it. |
| **Multi** | 16-part channel assignments, volume, tuning, note shift, static pan, output groups, and incoming MIDI routing. |
| **Song** | Three views: **Song** (block arrangement), **Pattern** (step grid, piano roll, event list, starters), and **Automation**. |
| **Clockwork** | Eight generative sequencers that run live or print directly into song blocks. |
| **Perform** | Four global macro knobs, XY pad, and the customizable 16-slot **Panel**. |
| **FX** | Six 3-slot effect buses with dedicated LFOs, step lanes, and modulation routing. |
| **Mixer** | 16 channel strips with sends, sidechain compressors, returns, and the full **Master** strip. |
| **Bottom Drawer** | Collapsible keyboard, Pitch/Mod 1/Mod 2 wheels, and tabs for **Play**, **Scale**, **Arp**, and **Display** (skins, scaling, high contrast, accessibility). |

---

## Installing

Download the zip for your computer from [Releases](../../releases): `Evenkeel-<version>-Windows.zip` or
`Evenkeel-<version>-macOS.zip` (one build for Apple Silicon and Intel Macs, macOS 11 or later). The builds aren't
signed with a paid developer certificate, so the first time, your computer warns you:

### Windows
1. Unzip it. Run `Evenkeel.exe` for the standalone app. If SmartScreen says *Windows protected your PC*, click
   **More info**, then **Run anyway**.
2. For the plugin, copy the `Evenkeel.vst3` folder to `C:\Program Files\Common Files\VST3` and rescan in your DAW.

### macOS
1. Unzip it (double-click). Move `Evenkeel.app` to Applications.
2. Plugins: copy `Evenkeel.component` (AU) to `~/Library/Audio/Plug-Ins/Components/` and `Evenkeel.vst3` to
   `~/Library/Audio/Plug-Ins/VST3/` (in Finder: Go > Go to Folder...).
3. The first time you open the app, macOS says it can't check it for malicious software. Close the message, then open
   **System Settings > Privacy & Security**, scroll down to *Evenkeel was blocked* and click **Open Anyway** (on macOS 14
   and earlier, right-click the app and choose **Open** also works).
4. If a DAW doesn't list the plugins, remove the download mark from them once in Terminal, then rescan:
   ```
   xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/Evenkeel.component ~/Library/Audio/Plug-Ins/VST3/Evenkeel.vst3 /Applications/Evenkeel.app
   ```

### The AI assistant (optional)
With the Claude desktop app open, double-click `Evenkeel.mcpb` from the zip, then in Evenkeel switch on
*Display > Allow AI assistants*.

## Support

Evenkeel is free and stays free: a spare-time project, made and tested by one person. If it's earned a place in your
setup, you can buy me a coffee: [buymeacoffee.com/bestchickcorea](https://buymeacoffee.com/bestchickcorea).
It's never needed: bug reports, voices you made and word of mouth help just as much.

## Installation & Building

### macOS
1. Install Apple Command Line Tools (`xcode-select --install`) and CMake (`brew install cmake ninja`).
2. Run `./build.sh` from the project folder. (The first build downloads JUCE and takes 5–10 minutes; subsequent builds take seconds.)
3. The standalone app opens automatically, and the AU/VST3 plugins install to `~/Library/Audio/Plug-Ins/`.

### Windows
* **Native (Visual Studio 2022)**: Open *x64 Native Tools Command Prompt for VS 2022* and run `build_windows.bat`. Copy `build\Evenkeel_artefacts\Release\VST3\Evenkeel.vst3` to `C:\Program Files\Common Files\VST3`.
* **Cross-Compile (macOS/Linux)**: Run `LLVM_MINGW=/path/to/llvm-mingw ./build_windows_cross.sh` to generate `evenkeel-windows.zip`.

---

## Project Structure & Testing

| Folder | Contents |
| :--- | :--- |
| `core/` | Dependency-free C++17 synthesis engine, disk/SysEx parsers, sequencer, FX, and song generator. |
| `plugin/` | JUCE UI, audio processor, DAW parameter tree, and AI MCP server. |
| `tools/` | CLI utilities (`evk_render`, `evk_song`, `evk_makerom`), hardware capture scripts (`./capture.sh`), and automated test suites (`param_test`, `route_test`, `proc_test`, `gen_test`, etc.). |

*(Note: The `Evenkeel Pocket` C engine and M-VAVE FM-1 firmware port now live in the sibling `evenkeel-pocket` / `evenkeel-fm1` project folder.)*

---

## Changelog

### Recent Updates (0.27.50 – 0.28.2)
* **0.28.2**: Evenkeel's own names in the code: `Sy77Disk` is now `VoiceFileDisk`, `Sy77Link` is `HardwareLink`, and the "Send to the SY77" code's names say `hardware`/`hw` (its saved settings carry over once from the old `sy77...` keys). The early investigation folder `reference/` is gone. What Evenkeel does and says on screen is unchanged.
* **0.28.1**: Three more model engines from Evenkeel FM1 0.9: **Analog** (two PolyBLEP oscillators: saw, square, pulse, triangle, a stack of three saws; hard sync, sub, noise, PWM, drift), **Morph** (two of 32 single cycles blended, with a sweep and an LFO; the cycles are Evenkeel's own, built from their harmonics and band-limited per note, so Morph settings pick different waves than Evenkeel FM1's ROM cycles) and **Drum** (kick, snare, tom, closed and open hat, clap, rim, cowbell). Each has its own Models tab page with a picture and ready-made settings (Analog's and Drum's are Evenkeel FM1's), takes its modulators as phase modulation (the hats, clap and cowbell take none), and plays at about the other models' level. The Analog pulse is centred properly (Evenkeel FM1 0.9.0's added its offset rather than removing it).
* **0.28.0**: Added the **Models** tab: Pluck, Tonewheel, Modal, Scanned and Formant engines (from Evenkeel FM1) usable as FM operators or in place of a sample element's wave, kept with the voice's mod matrix and silent in *Original only*. Evenkeel is now licensed AGPL-3.0-or-later (see *License*). Renamed the bank's "Clav Funk" voice to "Funk Keys" (bank 1.7).
* **0.27.67**: Renamed *Part* view to *Pattern* view; Randomize lines now follow the song's key; fixed silent bounces when using Clockwork lanes or live edits.
* **0.27.66**: Added a top-bar warning (with a one-click fix) when assigning a voice to a multi part set to volume 0.
* **0.27.65**: Added AI assistant support (`Evenkeel.mcpb` MCP extension) for patch design, audio measurement, and song generation.
* **0.27.64**: Fixed text contrast in the Generate window summary across different skins.
* **0.27.63**: Added *Movement*, *Expression*, and *Tone* dials to the Song Generator; fixed Windows MinGW manifest startup error.
* **0.27.60–0.27.62**: Built IMA ADPCM pocket wave ROM and C engine for M-VAVE FM-1, then moved it to its own repository (`evenkeel-pocket`).
* **0.27.59**: Added 64-bit Windows standalone and VST3 builds with full UTF-8 path support.
* **0.27.58**: Added Master EQ, tape/tube saturation, stereo width/mono bass, true-peak limiting, EBU R128 loudness metering, loudness-matched A/B reference track comparison, and 16-bit TPDF dither.
* **0.27.57**: Added per-part compressors with sidechain routing.
* **0.27.56**: Added Master strip (meters, compressor, brickwall limiter), top-bar stereo meter, FX bus Compressor, and separate Song/Pattern play buttons.
* **0.27.55**: Added **Export to DAW** (stems, MIDI, SysEx, SFZ/DecentSampler, DAWproject).
* **0.27.54**: Added draggable playhead across Song, Automation, and Piano Roll views; Clean slate reset on *New song*.
* **0.27.50–0.27.53**: Added customizable **Perform Panel** with undo support and live control-modulation indicators.

### Earlier Milestones (0.11 – 0.27.49)
* **0.27.39–0.27.49**: Replaced Lanes with **Clockwork** (8 generative sequencers with per-lane voice menus), added **Humanize**, UI **Skins**, Wave ROM 1.3 shaping, and expanded Song Generator to 51 genres with selective part generation.
* **0.27.35–0.27.38**: Made all banks directly editable, added **My voices** library, audio bounce/recording, batch disk folder bouncing, and **Send to the SY77** live hardware sync.
* **0.27.0–0.27.34**: Full hardware calibration across 1,800+ SY77 recordings (envelopes, levels, filters, resonance, LFOs, dynamic pan, effects, DC offset, element stagger) plus Voice Card and P1/P2 dump loading.
* **0.26.0–0.26.19**: Decoded disk pattern tables/chains, unified songs into editable **Blocks** with **Automation** lanes, added **Play Conditions**, **Parameter Locks**, the **6-bus FX Rack**, **Mixer**, **Original only** switch, and the initial **Song Generator**.
* **0.22.0–0.25.1**: Added 8-slot **Mod Matrix**, **Perform** tab (Macros & XY pad), **Tempo LFOs**, **Step Lanes**, note **Chance/Ratchets**, and disk pattern decoding.
* **0.11.0–0.21.2**: Built the 16-track sequencer, Euclidean lanes, internal bank, Wave ROM, full 45 FM algorithms, 1:1 parameter editor, and 4-element mode expansion.

---

## License

Evenkeel is free software: you can redistribute it and/or modify it under the terms of the **GNU Affero General Public License, version 3 or (at your option) any later version** (`AGPL-3.0-or-later`). The full text is in [`LICENSE`](LICENSE). Evenkeel is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

Copyright (C) 2026 The Evenkeel authors.

Third-party code it is built with:
* **JUCE 8** (fetched at build time), used under the AGPLv3 (the reason Evenkeel is AGPL: JUCE 8 is otherwise only available under a commercial licence).
* **The VST3 SDK** bundled with JUCE, used under the GPLv3 (its alternative to Steinberg's own licence); AGPLv3 section 13 allows the two to be combined.

Everything Evenkeel ships to play (its wave ROM, internal bank, effects, model engines and presets) is its own work. The modal engines' overtone ratios and the formant engine's vowel table are published physical and phonetic measurements, not anyone's code or samples.

## Trademarks

Evenkeel is an independent project and is not affiliated with, sponsored by, or endorsed by any of the companies named here. Yamaha and SY77 are trademarks of Yamaha Corporation; Evenkeel names them only to say which files it reads and which instrument it can talk to. VST is a registered trademark of Steinberg Media Technologies GmbH. Audio Unit, Logic and GarageBand are trademarks of Apple Inc. Ableton Live, FL Studio, Reaper, Cubase, Bitwig, Claude and other product names are trademarks of their respective owners and are used only to name compatible software. M-VAVE is a trademark of its owner, named only to identify the hardware Evenkeel FM1 runs on.
