// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - plays the disk's song: turns track events into timed note/control events per channel.
// Plain C++, no JUCE. Not thread-safe by itself: the processor calls it only from the audio thread.
#pragma once
#include "VoiceFileDisk.h"
#include "Sequence.h"
#include <array>
#include <cstdint>
#include <vector>

namespace evk {

struct SeqEvent {
    enum Kind : uint8_t { NoteOn, NoteOff, Control, Bend, AllOff, Aftertouch, Tempo };   // Tempo: the player's own
    int offset = 0;             // sample position within the block
    int channel = 0;            // 0-15
    Kind kind = NoteOn;
    int a = 0, b = 0;           // note/velocity, controller/value, bend lsb/msb
    NoteLocks locks{};          // note-ons: the step's parameter locks
    int track = -1;             // the song track it comes from (15 = the pattern track); -1 = not from the song
};

class SongPlayer {
public:
    struct Timed {
        uint32_t tick; uint8_t channel; SeqEvent::Kind kind; uint8_t a, b; uint8_t chance = 100; uint32_t src = 0;   // src: which note (for its chance)
        uint8_t cond = TrackEvent::Always, condA = 1, condB = 2;
        uint16_t occ = 0, occN = 1;
        NoteLocks locks{};
        int8_t track = -1;      // 0-14 the song's tracks, 15 the pattern track (mute / solo go by track, not channel)
        bool conditional() const { return chance < 100 || cond != TrackEvent::Always; }
    };
    struct Timeline { std::vector<Timed> events; uint32_t length = 0; };
    // Built on the message thread, then handed over (cheaply) under the processor's lock.
    static Timeline build(const Sequence& s);
    static Timeline build(const Song& s);           // the disk's song directly (the reference for tests)
    // Takes `t` (swapping: `t` gets the old timeline, to free outside the lock). keepPosition = an edit while playing.
    void setTimeline(Timeline& t, bool keepPosition);
    const Timeline& current() const { return tl; }

    void setSong(const Song* s);                    // convenience: build + set; stops playback
    // A stop is carried out at the next process(); a play asked for after it (in the same block) starts again then.
    void play() { const bool ok = openEnded || !tl.events.empty() || tl.length > 0; if (stopRequested) playAfterStop = ok; else playing = ok; }
    void stop() { stopRequested = true; playAfterStop = false; }
    void seek(double tick) { seekTarget = tick; }   // takes effect in the next process()
    void setLoop(bool l) { loop = l; }
    // While recording the transport runs on past the end of the song (or an empty song) instead of stopping there.
    void setOpenEnded(bool o) { openEnded = o; }

    bool isPlaying() const { return playing; }
    double position() const { return pos; }
    uint32_t length() const { return tl.length; }
    double tempoScale() const { return tempoMul; }   // relative tempo events (10-200%)

    // Advances by numSamples at the given tempo, appending events (sorted by offset) to out.
    void process(int numSamples, double sampleRate, double bpm, std::vector<SeqEvent>& out);

private:
    void releaseAll(int offset, std::vector<SeqEvent>& out);
    void locate(double tick);

    Timeline tl;
    double tempoMul = 1.0;
    size_t cursor = 0;
    double pos = 0;
    bool playing = false, loop = false, openEnded = false, stopRequested = false, playAfterStop = false;
    double seekTarget = -1;
    uint8_t sounding[16][128] = {};
    uint8_t skipped[16][128] = {};          // note-ons left out by their chance: their note-offs are left out too
    uint32_t pass = 0;                      // counts the times through (each pass rolls the chances again)
    uint32_t loops = 0;                     // times looped round since playing from a chosen point (for conditions)
    std::array<int8_t, 16> lastCond{};      // per channel: did the last conditional note play (1) or not (-1); 0 none yet
    struct Decided { uint32_t src = 0, pass = 0; bool plays = true; };
    std::array<Decided, 64> decided{};      // a note's answer, for all of its ratchet hits
    bool decide(const Timed& t);
public:
    // whether condition `cond` lets a note play: `iteration` = which time through (0 = first), prev = the channel's last
    // conditional note (1 played, -1 skipped, 0 none)
    static bool conditionHolds(uint8_t cond, int a, int b, uint32_t iteration, int prev);
private:
public:
    // whether note `src` plays on this pass, given its chance (the same answer for all of a ratcheted note's hits)
    bool rolls(uint32_t src, int chance) const;
};

} // namespace evk
