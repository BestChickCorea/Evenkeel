// SPDX-License-Identifier: AGPL-3.0-or-later
#include "SongPlayer.h"
#include <algorithm>
#include <cmath>

namespace evk {

namespace {
void sortTimeline(std::vector<SongPlayer::Timed>& t) {
    // same tick: note-offs first, so a repeated note retriggers cleanly
    std::stable_sort(t.begin(), t.end(), [](const SongPlayer::Timed& x, const SongPlayer::Timed& y) {
        if (x.tick != y.tick) return x.tick < y.tick;
        return (x.kind == SeqEvent::NoteOff) > (y.kind == SeqEvent::NoteOff);
    });
}
void addTrack(std::vector<SongPlayer::Timed>& out, const std::vector<TrackEvent>& t, uint8_t ch, uint32_t& src) {
    for (const auto& e : t) {
        switch (e.kind) {
            case TrackEvent::Note:
                if (e.a > 127 || e.b < 1 || e.b > 127) break;
                ++src;
                for (auto [at, g] : ratchetHits(e)) {
                    SongPlayer::Timed on{at, ch, SeqEvent::NoteOn, e.a, e.b, e.chance, src};
                    on.cond = e.cond; on.condA = e.condA; on.condB = e.condB; on.occ = e.occ; on.occN = e.occN; on.locks = e.locks;
                    SongPlayer::Timed off = on;
                    off.tick = at + g; off.kind = SeqEvent::NoteOff; off.b = 0;
                    out.push_back(on);
                    out.push_back(off);
                }
                break;
            case TrackEvent::Control: out.push_back({e.tick, ch, SeqEvent::Control, uint8_t(e.a & 127), uint8_t(e.b & 127)}); break;
            case TrackEvent::Bend: out.push_back({e.tick, ch, SeqEvent::Bend, uint8_t(e.a & 127), uint8_t(e.b & 127)}); break;
            case TrackEvent::Aftertouch: out.push_back({e.tick, ch, SeqEvent::Aftertouch, uint8_t(e.a & 127), 0}); break;
            case TrackEvent::Tempo: out.push_back({e.tick, ch, SeqEvent::Tempo, e.a, 0}); break;
        }
    }
}
}

SongPlayer::Timeline SongPlayer::build(const Sequence& s) {
    Timeline t;
    uint32_t src = 0;
    for (int i = 0; i <= Sequence::kTracks; ++i) {
        const size_t from = t.events.size();
        if (i < Sequence::kTracks) addTrack(t.events, s.tracks[size_t(i)], uint8_t(s.channel[size_t(i)] & 15), src);
        else addTrack(t.events, s.expandChain(), uint8_t(s.channel[15] & 15), src);
        for (size_t k = from; k < t.events.size(); ++k) t.events[k].track = int8_t(i);
    }
    sortTimeline(t.events);
    t.length = s.lengthTicks();
    return t;
}

SongPlayer::Timeline SongPlayer::build(const Song& song) {
    Timeline t;
    for (const auto& tr : song.tracks) {
        const uint8_t ch = uint8_t(song.channels[size_t(tr.number & 15)] & 15);
        for (const auto& e : tr.events) {
            switch (e.kind) {
                case SongEvent::Note:
                    if (e.a > 127 || e.b < 1 || e.b > 127) break;
                    t.events.push_back({e.tick, ch, SeqEvent::NoteOn, e.a, e.b});
                    t.events.push_back({e.tick + std::max<uint32_t>(1, e.gate), ch, SeqEvent::NoteOff, e.a, 0});
                    break;
                case SongEvent::Control: t.events.push_back({e.tick, ch, SeqEvent::Control, uint8_t(e.a & 127), uint8_t(e.b & 127)}); break;
                case SongEvent::Bend:    t.events.push_back({e.tick, ch, SeqEvent::Bend, uint8_t(e.a & 127), uint8_t(e.b & 127)}); break;
                case SongEvent::Aftertouch: t.events.push_back({e.tick, ch, SeqEvent::Aftertouch, uint8_t(e.a & 127), 0}); break;
                default: break;
            }
        }
    }
    sortTimeline(t.events);
    t.length = song.lengthTicks;
    return t;
}

void SongPlayer::setTimeline(Timeline& t, bool keepPosition) {
    std::swap(tl, t);
    if (keepPosition) {
        // carry on from the same place; notes the new timeline doesn't end are released at once by the caller's
        // next locate (only if positions moved) - keep sounding notes, they end at their own note-offs or on stop
        cursor = size_t(std::lower_bound(tl.events.begin(), tl.events.end(), pos,
                                         [](const Timed& e, double x) { return double(e.tick) < x; }) - tl.events.begin());
        return;
    }
    playing = false; stopRequested = false; playAfterStop = false; seekTarget = -1;
    pos = 0; cursor = 0; tempoMul = 1.0; loops = 0; lastCond.fill(0);
    for (auto& ch : sounding) for (auto& n : ch) n = 0;
}

void SongPlayer::setSong(const Song* s) {
    Timeline t = s ? build(*s) : Timeline{};
    setTimeline(t, false);
}

void SongPlayer::releaseAll(int offset, std::vector<SeqEvent>& out) {
    for (int c = 0; c < 16; ++c) {
        for (int n = 0; n < 128; ++n)
            if (sounding[c][n]) { out.push_back({offset, c, SeqEvent::NoteOff, n, 0}); sounding[c][n] = 0; }
        out.push_back({offset, c, SeqEvent::Bend, 0, 64});          // centre the pitch wheel
        out.push_back({offset, c, SeqEvent::Control, 64, 0});       // sustain off
    }
}

bool SongPlayer::rolls(uint32_t src, int chance) const {
    if (chance >= 100) return true;
    uint32_t h = src * 2654435761u ^ (pass + 1) * 0x85ebca6bu;
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return int(h % 100u) < chance;
}

bool SongPlayer::conditionHolds(uint8_t cond, int a, int b, uint32_t it, int prev) {
    switch (cond) {
        case TrackEvent::Every: { const int bb = std::max(1, b); return int(it % uint32_t(bb)) == std::clamp(a, 1, bb) - 1; }
        case TrackEvent::First: return it == 0;
        case TrackEvent::NotFirst: return it != 0;
        case TrackEvent::Pre: return prev > 0;
        case TrackEvent::NotPre: return prev < 0;
        default: return true;
    }
}

bool SongPlayer::decide(const Timed& t) {
    Decided& d = decided[t.src & 63];
    if (d.src == t.src && d.pass == pass) return d.plays;
    // which time through this note is: a pattern laid in several times by the pattern track counts its own repeats
    const uint32_t it = uint32_t(t.occ) + loops * std::max<uint32_t>(1, t.occN);
    const bool plays = conditionHolds(t.cond, t.condA, t.condB, it, lastCond[t.channel & 15]) && rolls(t.src, t.chance);
    lastCond[t.channel & 15] = plays ? 1 : -1;
    d = {t.src, pass, plays};
    return plays;
}

void SongPlayer::locate(double tick) {
    pos = std::max(0.0, tick);
    ++pass;                                        // a new time through: chances roll again
    for (auto& ch : skipped) for (auto& n : ch) n = 0;
    cursor = size_t(std::lower_bound(tl.events.begin(), tl.events.end(), pos,
                                     [](const Timed& e, double t) { return double(e.tick) < t; }) - tl.events.begin());
    // the relative tempo in force at this point
    tempoMul = 1.0;
    for (size_t i = 0; i < cursor; ++i) if (tl.events[i].kind == SeqEvent::Tempo) tempoMul = std::clamp(tl.events[i].a * 2, 10, 200) / 100.0;
}

void SongPlayer::process(int numSamples, double sr, double bpm, std::vector<SeqEvent>& out) {
    if (seekTarget >= 0) { releaseAll(0, out); locate(seekTarget); seekTarget = -1; loops = 0; lastCond.fill(0); }
    if (stopRequested) { stopRequested = false; playing = playAfterStop; playAfterStop = false; releaseAll(0, out); }
    if (!playing) return;

    const double ticksPerSample = std::max(1.0, bpm * tempoMul) * Song::ppq / 60.0 / sr;
    const double end = pos + ticksPerSample * numSamples;
    while (true) {
        while (cursor < tl.events.size() && double(tl.events[cursor].tick) < end) {
            const Timed& t = tl.events[cursor++];
            const int off = std::clamp(int((double(t.tick) - pos) / ticksPerSample), 0, numSamples - 1);
            if (t.kind == SeqEvent::Tempo) { tempoMul = std::clamp(t.a * 2, 10, 200) / 100.0; continue; }
            if (t.kind == SeqEvent::NoteOn && t.conditional() && !decide(t)) {
                if (skipped[t.channel][t.a] < 255) ++skipped[t.channel][t.a];
                continue;
            }
            if (t.kind == SeqEvent::NoteOff && t.conditional() && skipped[t.channel][t.a] > 0) { --skipped[t.channel][t.a]; continue; }
            if (t.kind == SeqEvent::NoteOn) {
                if (sounding[t.channel][t.a]) out.push_back({off, t.channel, SeqEvent::NoteOff, t.a, 0});
                sounding[t.channel][t.a] = 1;
            } else if (t.kind == SeqEvent::NoteOff) {
                if (!sounding[t.channel][t.a]) continue;
                sounding[t.channel][t.a] = 0;
            }
            SeqEvent ev{off, t.channel, t.kind, t.a, t.b};
            if (t.kind == SeqEvent::NoteOn) ev.locks = t.locks;
            ev.track = t.track;
            out.push_back(ev);
        }
        break;
    }
    pos = end;
    if (!openEnded && cursor >= tl.events.size() && pos >= double(tl.length)) {
        const int off = numSamples - 1;
        releaseAll(off, out);
        if (loop) { locate(0); ++loops; } else { playing = false; locate(0); loops = 0; lastCond.fill(0); }
    }
}

} // namespace evk
