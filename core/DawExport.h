// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the files Export to DAW writes, as plain C++ (no JUCE): a standard MIDI file of what was played, a
// DAWproject's project.xml (the open project format Bitwig Studio, Studio One and Cubase read), and sample instrument
// files (SFZ, and DecentSampler's .dspreset) for voices recorded note by note. The plugin renders the audio and puts
// the folder together (plugin/ExportView.cpp).
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace evk::dawx {

// An event a part got, in song clocks (96 a quarter note). kind: 0 note on, 1 note off, 2 controller, 3 pitch bend
// (a = lsb, b = msb), 5 channel pressure (the player's SeqEvent kinds).
struct Ev { double tick; uint8_t kind, a, b; };
struct Track {
    std::string name;
    int channel = 0;                          // 0-15
    std::vector<Ev> events;
};
struct Song {
    std::string name;
    int ppq = 96;
    std::vector<std::pair<double, double>> tempo;        // (tick, bpm), first at 0
    struct Meter { uint32_t tick; int beats, unit; };
    std::vector<Meter> meters;                           // first at 0
    std::vector<std::pair<uint32_t, std::string>> markers;
    double endTick = 0;                                  // where the song ends (notes still on are let go there)
};

// Type 1: a tempo track (tempo changes, time signatures, markers, the song's name), then one track per Track.
std::vector<uint8_t> midiFile(const Song& song, const std::vector<Track>& tracks);

// Notes from a track's ons and offs (an on with no off ends at the song's end).
struct Note { double tick, length; int key, velocity, channel; };
std::vector<Note> notesOf(const Track& t, double endTick);

// Seconds at a song clock, following the tempo changes.
double secondsAt(const Song& song, double tick);

// DAWproject: each audio track is a stem (a WAV inside the project) from the song's start; each notes track has the
// part's notes as one clip (no instrument on it: add one, or Evenkeel). The markers are the song's sections.
struct ProjectTrack {
    std::string name, color;                  // color "#rrggbb"
    std::string audioPath;                    // inside the project ("audio/01 Bass.wav"); empty: a notes track
    double audioSeconds = 0;
    int sampleRate = 48000;
    std::vector<Note> notes;
};
std::string projectXml(const Song& song, const std::vector<ProjectTrack>& tracks, const std::string& appVersion);
std::string metadataXml(const std::string& title, const std::string& comment);

// A sample instrument: one recorded note per zone, its root key, the keys and velocities it plays.
struct Zone { std::string file; int root, lo, hi, loVel, hiVel; };
std::string sfz(const std::vector<Zone>& zones, const std::string& folder, double release);
std::string decentSampler(const std::vector<Zone>& zones, const std::string& folder, double release);

std::string xmlEscape(const std::string& s);

} // namespace evk::dawx
