// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks the sequencer core: disk songs convert without changing a single played event; the pattern chain (with
// nested repeats); every Song edit job and Pattern job as the manual describes it; recording merges (overdub,
// replace, punch, quantize); Euclidean rhythms; MIDI file export; session storage.
// usage: seq_test [DISK.T0x ...]
#include "../core/Sequence.h"
#include "../core/SongPlayer.h"
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <tuple>
using namespace evk;

static int fails = 0;
static void check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); fails += !ok; }
static TrackEvent note(uint32_t tick, int key, int vel = 100, uint32_t gate = 48) { TrackEvent e; e.tick = tick; e.a = uint8_t(key); e.b = uint8_t(vel); e.gate = gate; return e; }
static TrackEvent cc(uint32_t tick, int num, int val) { TrackEvent e; e.tick = tick; e.kind = TrackEvent::Control; e.a = uint8_t(num); e.b = uint8_t(val); return e; }
static std::string pat(const std::vector<bool>& v) { std::string s; for (bool b : v) s += b ? 'x' : '.'; return s; }

int main(int argc, char** argv) {
    // ---- disk songs: the sequencer plays exactly what the disk's song player played ----
    int songs = 0, same = 0, chainSongs = 0, chainPlays = 0, asBlocks = 0, blockCount = 0, clipCount = 0;
    for (int f = 1; f < argc; ++f) {
        DiskImage d; std::string err;
        if (!DiskImage::load(argv[f], d, err) || d.song.empty()) continue;
        ++songs;
        Sequence q = Sequence::fromDisk(d.song);
        {   // the song as blocks (as Evenkeel opens it) plays the same notes, at the same times, on the same channels
            Sequence bq = q;
            tracksToBlocks(bq);
            blockCount += int(bq.blocks.size()); clipCount += int(bq.clips.size());
            bool tapeLeft = !bq.chain.empty();
            for (auto& t : bq.tracks) tapeLeft = tapeLeft || !t.empty();
            auto x = SongPlayer::build(q), y = SongPlayer::build(bq.withBlocks());
            auto key = [](const SongPlayer::Timed& e) { return std::make_tuple(e.tick, e.channel, int(e.kind), e.a, e.b); };
            std::vector<decltype(key(x.events[0]))> kx, ky;
            for (auto& e : x.events) kx.push_back(key(e));
            for (auto& e : y.events) ky.push_back(key(e));
            std::sort(kx.begin(), kx.end()); std::sort(ky.begin(), ky.end());
            asBlocks += !tapeLeft && kx == ky;
        }
        if (!q.chain.empty()) {           // the pattern track plays too, on its own channel
            const auto withChain = SongPlayer::build(q);
            uint32_t n = 0; q.expandChain(&n);
            ++chainSongs; chainPlays += withChain.events.size() > SongPlayer::build(d.song).events.size() && n > 0;
            q.chain.clear();
        }
        const auto a = SongPlayer::build(d.song), b = SongPlayer::build(q);
        bool eq = a.events.size() == b.events.size();
        for (size_t i = 0; eq && i < a.events.size(); ++i)
            eq = a.events[i].tick == b.events[i].tick && a.events[i].channel == b.events[i].channel && a.events[i].kind == b.events[i].kind
              && a.events[i].a == b.events[i].a && a.events[i].b == b.events[i].b;
        // the sequencer's length runs to the end of the bar where the last note stops ringing (the disk's stops at the last note-on)
        uint32_t lastEnd = 0;
        for (auto& t : d.song.tracks) for (auto& ev : t.events) if (ev.kind == SongEvent::Note) lastEnd = std::max(lastEnd, ev.tick + uint32_t(ev.gate));
        same += eq && b.length >= a.length && b.length >= lastEnd && (b.length == 0 ? a.length == 0 : b.length == q.barStart(q.barAt(b.length - 1) + 1)
                && b.length - std::max(a.length, lastEnd) <= q.barLength(q.barAt(b.length - 1)));
    }
    if (songs) { std::printf("     %d disk songs\n", songs);
        std::printf("     as blocks: %d blocks of %d clips in all\n", blockCount, clipCount);
        check(asBlocks == songs, "every disk song turned into blocks plays exactly the same events (tracks and pattern track)"); check(same == songs, "disk songs play identically through the sequencer (every event, same order; pattern track aside)");
               check(chainSongs == 1 && chainPlays == 1, "a disk's pattern track plays along with its song"); }
    // ---- the disks' patterns: numbered from the table, whole bars, and found again in the songs built from them ----
    {
        int disks = 0, pats = 0, byTable = 0, whole = 0, exact = 0, found = 0, notesIn = 0, odd = 0, chains = 0, chainOk = 0;
        for (int f = 1; f < argc; ++f) {
            DiskImage d; std::string err;
            if (!DiskImage::load(argv[f], d, err) || d.song.patterns.empty()) continue;
            ++disks;
            byTable += d.song.patternsByTable;
            const Sequence q = Sequence::fromDisk(d.song);
            if (!q.chain.empty()) {
                ++chains;
                int depth = 0; bool ok = true;
                for (const auto& st : q.chain) {
                    if (st.kind == ChainStep::Play) ok = ok && !q.patterns[size_t(st.value - 1)].empty();
                    else depth += st.kind == ChainStep::RepeatBegin ? 1 : -1;
                    ok = ok && depth >= 0;
                }
                int b1 = 4, u1 = 4;
                const auto& first = q.patterns[size_t(q.chain[0].value - 1)];
                ok = ok && depth == 0 && q.chain[0].kind == ChainStep::Play && !d.song.meters.empty() && decodeMeter(d.song.meters[0], b1, u1)
                     && uint32_t(first.bars) * Sequence::ticksPerBar(first.beatsPerBar, first.beatUnit) == Sequence::ticksPerBar(b1, u1);
                chainOk += ok;
                std::string c;
                for (const auto& st : q.chain) c += st.kind == ChainStep::Play ? " " + std::to_string(st.value) : st.kind == ChainStep::RepeatBegin ? " [" : " ]x" + std::to_string(st.value);
                std::printf("     %s pattern track:%s\n", argv[f], c.c_str());
            }
            std::string line = std::string("     ") + argv[f] + ":";
            for (const auto& sp : d.song.patterns) {
                ++pats;
                const auto& p = q.patterns[size_t(sp.number - 1)];
                const uint32_t plen = uint32_t(sp.bars) * Sequence::ticksPerBar(sp.beatsPerBar, sp.beatUnit);
                whole += sp.track.lengthTicks <= plen; exact += sp.track.lengthTicks == plen;
                if (sp.beatsPerBar != 4 || sp.beatUnit != 4) { ++odd; line += " [" + std::to_string(sp.beatsPerBar) + "/" + std::to_string(sp.beatUnit) + "]"; }
                int n = 0; for (auto& e : p.events) n += e.kind == TrackEvent::Note;
                notesIn += n;
                // a song track holding this pattern's notes (all of them, same keys and spacing) at some bar
                bool hit = false;
                std::vector<const TrackEvent*> pn; for (auto& e : p.events) if (e.kind == TrackEvent::Note) pn.push_back(&e);
                for (int t = 0; t < Sequence::kTracks && !hit && !pn.empty(); ++t) {
                    const auto& tr = q.tracks[size_t(t)];
                    for (size_t i = 0; i < tr.size() && !hit; ++i) {
                        if (tr[i].kind != TrackEvent::Note || tr[i].a != pn[0]->a || tr[i].tick < pn[0]->tick) continue;
                        const uint32_t base = tr[i].tick - pn[0]->tick;
                        if (base % 384 != 0) continue;
                        size_t m = 0;
                        for (auto* e : pn)
                            for (auto& x : tr) if (x.kind == TrackEvent::Note && x.tick == base + e->tick && x.a == e->a) { ++m; break; }
                        hit = m == pn.size();
                    }
                }
                found += hit;
                line += " " + std::to_string(sp.number) + "(" + std::to_string(sp.bars) + " bar" + (sp.bars == 1 ? "" : "s") + ", " + std::to_string(n) + " notes" + (hit ? ", in the song" : "") + ")";
            }
            std::printf("%s\n", line.c_str());
        }
        if (disks) {
            std::printf("     %d disks with patterns: %d patterns, %d notes; %d found again note for note in a song track\n", disks, pats, notesIn, found);
            check(byTable == disks, "every disk's pattern table points exactly at its pattern blocks (true pattern numbers)");
            std::printf("     %d of %d patterns' data runs exactly the length their table entry gives\n", exact, pats);
            check(whole == pats && exact == pats, "every pattern's data runs exactly the bars and time signature its table entry gives");
            check(odd == 1, "one pattern isn't 4/4 (COREA_1's 1/4 pickup)");
            check(chains == 1 && chainOk == chains, "the one disk with a pattern track: it names stored patterns, its repeats pair up, and it opens with a pattern as long as the song's first bar");
        }
    }


    // ---- time signature changes ----
    {
        bool corea = false;
        for (int f = 1; f < argc; ++f) {
            if (std::string(argv[f]).find("COREA_1") == std::string::npos) continue;
            DiskImage d; std::string err;
            if (!DiskImage::load(argv[f], d, err)) continue;
            const Sequence q = Sequence::fromDisk(d.song);
            corea = q.beatsPerBar == 4 && q.beatUnit == 4 && q.meterChanges.size() == 2 && q.meterChanges[0] == MeterChange{1, 1, 4}
                    && q.meterChanges[1] == MeterChange{2, 4, 4} && q.barStart(2) == 96 && q.barStart(3) == 96 + 384 && q.barAt(95) == 1 && q.barAt(96) == 2;
        }
        check(corea || argc < 2, "COREA_1's song opens with its 1/4 bar, then 4/4 (bar 2 starts at clock 96)");
        Sequence m;
        m.setMeter(5, 8, 6, 8);               // bars 5-8 in 6/8
        check(m.meterChanges.size() == 2 && m.barLength(5) == 288 && m.barLength(9) == 384 && m.barStart(6) == 4 * 384 + 288 && m.barAt(4 * 384 + 300) == 6,
              "a time signature set on a range of bars: those bars change, the bar after keeps its own");
        m.tracks[0] = {note(m.barStart(10), 60)};
        check(m.lengthBars() == 10 && m.lengthTicks() == m.barStart(11), "the song's length follows the changed bars");
        const auto bytes = serialize(m);
        Sequence back;
        check(bytes[4] == 4 && deserialize(bytes, back) && back.meterChanges == m.meterChanges, "sessions keep the time signature changes (format 4)");
        Sequence del = m;
        jobDeleteMeasures(del, {5, 6});
        check(del.barLength(5) == 288 && del.barLength(6) == 288 && del.barLength(7) == 384 && del.tracks[0][0].tick == del.barStart(8),
              "deleting bars takes their time signatures out too, and the rest move up");
        Sequence ins = m;
        jobCreateMeasures(ins, 5, 2);
        check(ins.barLength(5) == 288 && ins.barLength(10) == 288 && ins.barLength(11) == 384 && ins.tracks[0][0].tick == m.barStart(10) + 2 * 288,
              "inserted bars take the time signature of the bar they go before");
        const auto mid = toMidiFile(m);
        int sigs = 0;
        for (size_t i = 0; i + 2 < mid.size(); ++i) sigs += mid[i] == 0xFF && mid[i + 1] == 0x58 && mid[i + 2] == 0x04;
        check(sigs == 3, "the MIDI file has a time signature event at the start and at each change");
        m.setMeter(1, 999, 3, 4);
        check(m.meterChanges.empty() && m.beatsPerBar == 3, "setting the whole song's time signature clears the changes");
    }

    Sequence s;                      // 4/4: a bar is 384 clocks
    check(s.ticksPerBar() == 384 && s.barStart(3) == 768, "96 clocks per quarter note; bars are 1-based");

    // ---- the pattern track ----
    s.patterns[0].bars = 1; s.patterns[0].events = {note(0, 36)};
    s.patterns[1].bars = 2; s.patterns[1].events = {note(0, 38), note(384, 38)};
    s.chain = {{ChainStep::Play, 1}, {ChainStep::RepeatBegin, 0}, {ChainStep::Play, 2}, {ChainStep::Play, 1}, {ChainStep::RepeatEnd, 3}, {ChainStep::Play, 2}};
    uint32_t len = 0;
    auto ex = s.expandChain(&len);
    check(len == 12 * 384 && ex.size() == 1 + 3 * 3 + 2, "chain: patterns play in order, a repeat plays its parts 3 times");
    // the manual's nested example: [05, 12, 05, 12, 05, 12, 07] x 3
    s.patterns[4].bars = 1; s.patterns[4].events = {note(0, 50)};
    s.patterns[11].bars = 1; s.patterns[11].events = {note(0, 51)};
    s.patterns[6].bars = 1; s.patterns[6].events = {note(0, 52)};
    s.chain = {{ChainStep::RepeatBegin, 0}, {ChainStep::RepeatBegin, 0}, {ChainStep::Play, 5}, {ChainStep::Play, 12}, {ChainStep::RepeatEnd, 3},
               {ChainStep::Play, 7}, {ChainStep::RepeatEnd, 3}};
    ex = s.expandChain(&len);
    std::string order;
    for (auto& e : ex) order += e.a == 50 ? "5," : e.a == 51 ? "12," : "7,";
    check(order == std::string("5,12,5,12,5,12,7,").append("5,12,5,12,5,12,7,").append("5,12,5,12,5,12,7,"), "nested repeats unroll as in the manual's example");
    {   // the pattern track's channel: its notes go out on that channel, still marked as the pattern track (mute / solo)
        Sequence c;
        c.patterns[0].bars = 1; c.patterns[0].events = {note(0, 36)};
        c.tracks[2] = {note(0, 60)};
        c.chain = {{ChainStep::Play, 1}};
        c.channel[15] = 2;
        auto tl = SongPlayer::build(c);
        bool pat = false, trk = false;
        for (const auto& e : tl.events)
            if (e.kind == SeqEvent::NoteOn) { pat = pat || (e.a == 36 && e.channel == 2 && e.track == 15); trk = trk || (e.a == 60 && e.channel == 2 && e.track == 2); }
        SongPlayer pl; auto tl2 = tl; pl.setTimeline(tl2, false); pl.play();
        std::vector<SeqEvent> out; pl.process(512, 48000, 120, out);
        bool tagged = false;
        for (auto& e : out) tagged = tagged || (e.kind == SeqEvent::NoteOn && e.a == 36 && e.track == 15);
        check(pat && trk && tagged, "pattern track on channel 3: shares the channel with track 3, each note still knows its track");
        Sequence back;
        check(deserialize(serialize(c), back) && back.channel[15] == 2, "the pattern track's channel is saved with the session");
    }
    s.chain.clear();

    // ---- Song edit jobs ----
    auto& t = s.tracks[0];
    t = {note(50, 60, 96, 30), note(400, 62, 40, 100)};
    jobQuantize(t, s, {1, 2}, 16, true);
    check(t[0].tick == 48 && t[0].gate == 24 && t[1].tick == 408 && t[1].gate == 96, "1 quantize: to the nearest 1/16 (24 clocks), gate time too");
    jobModifyGate(t, s, {1, 1}, 50, 10);
    check(t[0].gate == 22 && t[1].gate == 96, "2 modify gate: rate, then offset, only in the chosen bars");
    jobModifyVelocity(t, s, {1, 2}, 0, 0);
    check(t[0].b == 64 && t[1].b == 64, "3 modify velocity: rate 0% sets every velocity to 64");
    t[0].b = 96; jobModifyVelocity(t, s, {1, 1}, 200, 10);
    check(t[0].b == 127, "3 modify velocity: 200% doubles the distance from 64, limited to 127");
    t = {note(0, 60, 60), note(384, 60, 60), note(767, 60, 60)};
    jobCrescendo(t, s, {1, 2}, 40);
    check(t[0].b == 60 && t[1].b == 80 && t[2].b == 100, "4 crescendo: velocity rises to the range by the end of the last bar");
    jobTranspose(t, s, {1, 2}, 70);
    check(t[0].a == 127, "5 transpose: limited to G8 (127)");
    t.clear();
    for (int i = 0; i < 8; ++i) t.push_back(cc(uint32_t(i * 10), 1, i * 10));
    t.push_back(cc(5, 64, 127)); t.push_back(cc(6, 64, 0));
    sortEvents(t);
    jobThinOut(t, s, {1, 1}, false, false, true);
    int c1 = 0, c64 = 0;
    for (auto& e : t) (e.a == 1 ? c1 : c64)++;
    check(c1 == 4 && c64 == 2, "6 thin out: every other continuous controller removed; switches (sustain) kept");
    jobEraseEvents(t, s, {1, 1}, false, false, true);
    check(t.empty(), "7 erase event: control changes erased");
    t = {note(0, 39), note(10, 40)};
    jobNoteShift(t, s, {1, 1}, 39, 42);
    check(t[0].a == 42 && t[1].a == 40, "8 note shift: only that note number moves");
    jobMoveClock(t, s, {1, 1}, -99);
    check(t[0].tick == 0, "9 move clock: earlier, never before the start");
    jobMoveClock(t, s, {1, 1}, 30);
    check(t[0].tick == 30 && t[1].tick == 30, "9 move clock: later by the clocks given");
    t = {note(0, 60), note(384, 61), note(800, 99)};
    jobCopyMeasures(t, t, s, {1, 1}, 3, 2);
    int at3 = 0, at4 = 0, lost = 0;
    for (auto& e : t) { if (e.tick == 768 && e.a == 60) ++at3; if (e.tick == 1152 && e.a == 60) ++at4; if (e.a == 99) ++lost; }
    check(at3 == 1 && at4 == 1 && lost == 0, "10 copy measure: bar 1 copied twice from bar 3, replacing what was there");
    jobEraseMeasures(t, s, {3, 4});
    check(t.size() == 2, "11 erase measure: bars emptied");
    s.tracks[1] = {note(384 * 3, 70)};
    t = {note(0, 60), note(384, 61), note(384 * 2, 62)};
    jobDeleteMeasures(s, {2, 2});
    check(t.size() == 2 && t[1].tick == 384 && t[1].a == 62 && s.tracks[1][0].tick == 384 * 2, "12 delete measure: following bars move up in every track");
    jobCreateMeasures(s, 2, 2);
    check(t[1].tick == 384 * 3 && s.tracks[1][0].tick == 384 * 4, "13 create measure: empty bars inserted, following bars move down");
    jobMixTrack(s.tracks[1], t, s, {1, 99});
    check(t.size() == 3 && t[2].a == 70, "14 mix track: another track's data added");
    jobEraseTrack(s.tracks[1]);
    check(s.tracks[1].empty(), "15 erase track");
    // pattern jobs
    t = {note(384, 40), note(500, 41), note(384 * 3, 42)};
    jobGetPattern(s, 1, {2, 2}, 9);
    check(s.patterns[8].bars == 1 && s.patterns[8].events.size() == 2 && s.patterns[8].events[0].tick == 0, "pattern job 2 get pattern: bars of a track become a pattern");
    jobCopyPattern(s, 9, 10);
    check(s.patterns[9].events.size() == 2, "pattern job 1 copy pattern");
    jobPutPattern(s, 10, 2, 5);
    check(s.tracks[1].size() == 2 && s.tracks[1][0].tick == 384 * 4, "pattern job 3 put pattern: a pattern placed into a track at a bar");
    jobClearSong(s);
    check(s.empty() && !s.patterns[9].empty(), "16 clear song: tracks and chain cleared; patterns stay (they belong to pattern mode)");

    // ---- recording ----
    t = {note(0, 60), note(384, 61), note(768, 62)};
    mergeTake(t, {note(390, 72), note(1000, 73)}, 384, 768, true, 24);
    check(t.size() == 3 && t[1].a == 72 && t[1].tick == 384, "punch-in, replace: only the punch range changes; the take is quantized");
    mergeTake(t, {note(10, 80)}, 0, 384 * 4, false, 0);
    check(t.size() == 4 && t[0].a == 60 && t[1].a == 80, "overdub keeps what was there");

    // ---- Euclidean rhythms ----
    check(pat(euclid(8, 3, 0)) == "x..x..x.", "E(3,8) = x..x..x. (the tresillo)");
    check(pat(euclid(16, 4, 0)) == "x...x...x...x...", "E(4,16) = four on the floor");
    const auto e58 = pat(euclid(8, 5, 0));
    bool even = true; int gaps[8] = {}, ng = 0, last = -1, first = -1;
    for (int i = 0; i < 8; ++i) if (e58[size_t(i)] == 'x') { if (last >= 0) gaps[ng++] = i - last; else first = i; last = i; }
    gaps[ng++] = 8 - last + first;
    for (int i = 0; i < ng; ++i) even &= gaps[i] == 1 || gaps[i] == 2;
    check(even && ng == 5, "E(5,8): five hits, as evenly spread as possible");
    check(pat(euclid(8, 3, 1)) == ".x..x..x", "rotation moves the hits later");
    check(pat(euclid(5, 0, 0)) == "....." && pat(euclid(4, 9, 0)) == "xxxx", "0 pulses is silent; more pulses than steps fills every step");
    EuclidLane l; l.on = true; l.steps = 16; l.pulses = 4; l.division = 16; l.note = 36; l.velocity = 90; l.accent = 20; l.gatePercent = 50;
    const auto printed = printLanes({l}, 384, 2);
    check(printed.size() == 8 && printed[1].tick == 96 && printed[0].b == 110 && printed[1].b == 90 && printed[0].gate == 12,
          "print: 2 bars of E(4,16) in 1/16 steps, accent on each cycle's first hit, gate 50% of a step");

    // ---- MIDI file ----
    s = Sequence();
    s.tempo = 100;
    s.tracks[0] = {note(0, 60), note(96, 64), cc(100, 7, 90)};
    s.tracks[2] = {note(0, 36)};
    s.patterns[0].bars = 1; s.patterns[0].events = {note(0, 42), note(192, 42)};
    s.chain = {{ChainStep::Play, 1}, {ChainStep::Play, 1}};
    const auto mid = toMidiFile(s);
    int chunks = 0, noteOns = 0, ends = 0; bool tempoOk = false;
    size_t p = 14;
    while (p + 8 <= mid.size() && !std::memcmp(mid.data() + p, "MTrk", 4)) {
        const uint32_t n = uint32_t(mid[p + 4]) << 24 | uint32_t(mid[p + 5]) << 16 | uint32_t(mid[p + 6]) << 8 | mid[p + 7];
        for (size_t i = p + 8; i + 2 < p + 8 + n; ++i) {
            if ((mid[i] & 0xF0) == 0x90 && mid[i + 2] > 0 && mid[i - 1] < 0x80) ++noteOns;
            if (mid[i] == 0xFF && mid[i + 1] == 0x51 && mid[i + 3] == 0x09 && mid[i + 4] == 0x27 && mid[i + 5] == 0xC0) tempoOk = true;   // 600000 us = 100 bpm
        }
        if (n >= 3 && mid[p + 8 + n - 3] == 0xFF && mid[p + 8 + n - 2] == 0x2F) ++ends;
        p += 8 + n; ++chunks;
    }
    check(!std::memcmp(mid.data(), "MThd", 4) && mid[9] == 1 && mid[11] == 17 && mid[13] == 96 && chunks == 17 && ends == 17,
          "MIDI file: type 1, 17 tracks (tempo + 15 + pattern track), 96 per quarter, every track ends properly");
    check(noteOns == 3 + 4 && tempoOk, "MIDI file: every note (the pattern track unrolled) and the tempo");

    // ---- sessions ----
    s.name = "Test song"; s.beatsPerBar = 7; s.beatUnit = 8; s.channel[3] = 9; s.barsMin = 12;
    Sequence back;
    check(deserialize(serialize(s), back) && back.name == s.name && back.beatsPerBar == 7 && back.channel[3] == 9 && back.barsMin == 12
          && back.tracks[0].size() == 3 && back.patterns[0].events.size() == 2 && back.chain.size() == 2 && back.tempo == 100,
          "session storage: the whole sequence comes back");
    std::vector<uint8_t> junk = serialize(s);
    junk.resize(junk.size() / 2);
    check(!deserialize(junk, back) && back.name == s.name, "a damaged session doesn't load half a song");


    // ---- note chance and ratchets (Evenkeel additions) ----
    {
        Sequence q;
        q.tempo = 120;
        TrackEvent n; n.kind = TrackEvent::Note; n.a = 60; n.b = 100; n.tick = 0; n.gate = 96; n.ratchet = 4;
        q.tracks[0].push_back(n);
        auto tl = SongPlayer::build(q);
        int ons = 0; uint32_t last = 0; bool even = true;
        for (const auto& e : tl.events) if (e.kind == SeqEvent::NoteOn) { if (ons) even = even && e.tick - last == 24; last = e.tick; ++ons; }
        check(ons == 4 && even, "a 4x ratchet: four hits, 1/16 apart on a quarter note");
        int offs = 0; for (const auto& e : tl.events) if (e.kind == SeqEvent::NoteOff) { ++offs; even = even && e.tick % 24 == 18; }
        check(offs == 4 && even, "each hit ends before the next (a 3/4 gate)");
        // chance: 50% over many passes; a ratcheted note plays all its hits or none
        Sequence c;
        TrackEvent m = n; m.ratchet = 2; m.chance = 50; c.tracks[0].push_back(m);
        TrackEvent sure = n; sure.ratchet = 1; sure.chance = 100; sure.a = 64; sure.tick = 90;   // after both hits
        c.tracks[0].push_back(sure);
        SongPlayer pl;
        auto t2 = SongPlayer::build(c);
        pl.setTimeline(t2, false);
        pl.setLoop(true);
        pl.play();
        int played = 0, passes = 0, sureCount = 0, partial = 0;
        std::vector<SeqEvent> out;
        int inPass = 0;
        for (int blk = 0; blk < 1600; ++blk) {              // 200 s: 100 passes of the one-bar song (2 s at 120 bpm)
            out.clear();
            pl.process(6000, 48000, 120, out);
            for (const auto& e : out) {
                if (e.kind == SeqEvent::NoteOn && e.a == 60) ++inPass;
                if (e.kind == SeqEvent::NoteOn && e.a == 64) { ++sureCount; if (inPass == 2) ++played; else if (inPass != 0) ++partial; inPass = 0; ++passes; }
            }
        }
        std::printf("      chance 50%%: played %d of %d passes; the 100%% note %d times\n", played, passes, sureCount);
        check(passes >= 95 && played > passes * 35 / 100 && played < passes * 65 / 100, "a 50% note plays about half the time");
        check(partial == 0, "... and a ratcheted note plays all its hits or none");
        check(sureCount == passes, "a 100% note always plays");
        // ---- play conditions and parameter locks ----
        {
            check(SongPlayer::conditionHolds(TrackEvent::Every, 1, 2, 0, 0) && !SongPlayer::conditionHolds(TrackEvent::Every, 1, 2, 1, 0)
                  && SongPlayer::conditionHolds(TrackEvent::Every, 3, 4, 6, 0) && SongPlayer::conditionHolds(TrackEvent::First, 1, 2, 0, 0)
                  && !SongPlayer::conditionHolds(TrackEvent::First, 1, 2, 3, 0) && SongPlayer::conditionHolds(TrackEvent::NotFirst, 1, 2, 3, 0)
                  && SongPlayer::conditionHolds(TrackEvent::Pre, 1, 2, 0, 1) && !SongPlayer::conditionHolds(TrackEvent::Pre, 1, 2, 0, -1)
                  && SongPlayer::conditionHolds(TrackEvent::NotPre, 1, 2, 0, -1), "conditions: A:B, first, not first, previous played / skipped");
            // a looping one-bar song: count which passes each note plays on
            auto run = [&](const Sequence& q, int passesWanted, std::vector<std::vector<int>>& plays) {
                SongPlayer pl; auto t = SongPlayer::build(q);
                pl.setTimeline(t, false); pl.setLoop(true); pl.play();
                std::vector<SeqEvent> out;
                plays.assign(size_t(passesWanted), {});
                double lastPos = -1; int pass = 0;
                for (int blk = 0; blk < 100000 && pass < passesWanted; ++blk) {
                    out.clear();
                    pl.process(4800, 48000, 120, out);
                    for (const auto& e : out) if (e.kind == SeqEvent::NoteOn) plays[size_t(pass)].push_back(e.a);
                    if (pl.position() < lastPos) ++pass;
                    lastPos = pl.position();
                }
            };
            Sequence q;
            TrackEvent base; base.kind = TrackEvent::Note; base.b = 100; base.gate = 48;
            TrackEvent e1 = base; e1.tick = 0; e1.a = 60; e1.cond = TrackEvent::Every; e1.condA = 1; e1.condB = 2;
            TrackEvent e2 = base; e2.tick = 96; e2.a = 62; e2.cond = TrackEvent::First;
            TrackEvent e3 = base; e3.tick = 192; e3.a = 64; e3.cond = TrackEvent::NotFirst;
            TrackEvent e4 = base; e4.tick = 240; e4.a = 65; e4.cond = TrackEvent::Every; e4.condA = 2; e4.condB = 3;
            TrackEvent e5 = base; e5.tick = 288; e5.a = 67; e5.cond = TrackEvent::NotPre;          // plays when 65 didn't
            q.tracks[0] = {e1, e2, e3, e4, e5};
            q.barsMin = 1;
            std::vector<std::vector<int>> plays;
            run(q, 6, plays);
            auto has = [&](int pass, int note) { for (int n : plays[size_t(pass)]) if (n == note) return true; return false; };
            bool ok = true;
            for (int p = 0; p < 6; ++p) {
                ok = ok && has(p, 60) == (p % 2 == 0) && has(p, 62) == (p == 0) && has(p, 64) == (p != 0)
                        && has(p, 65) == (p % 3 == 1) && has(p, 67) == (p % 3 != 1);
            }
            std::string got;
            for (int p = 0; p < 6; ++p) { got += "["; for (int n : plays[size_t(p)]) got += std::to_string(n) + " "; got += "]"; }
            std::printf("      six passes: %s\n", got.c_str());
            check(ok, "a looping song: 1:2 every other pass, First once, Not first after, 2:3 on the second of three, Previous skipped when it didn't play");
            // the pattern track: a pattern laid in four times counts its own repeats
            Sequence c2;
            c2.patterns[0].bars = 1;
            TrackEvent pn = base; pn.a = 70; pn.cond = TrackEvent::Every; pn.condA = 1; pn.condB = 2;
            c2.patterns[0].events = {pn};
            c2.chain = {{ChainStep::RepeatBegin, 0}, {ChainStep::Play, 1}, {ChainStep::RepeatEnd, 4}};
            auto tl2 = SongPlayer::build(c2);
            int laid = 0; for (const auto& t : tl2.events) laid += t.kind == SeqEvent::NoteOn;
            SongPlayer pl2; pl2.setTimeline(tl2, false); pl2.play();
            std::vector<SeqEvent> out2; int heard = 0;
            for (int blk = 0; blk < 200; ++blk) { out2.clear(); pl2.process(4800, 48000, 120, out2); for (const auto& e : out2) heard += e.kind == SeqEvent::NoteOn; }
            check(laid == 4 && heard == 2, "a 1:2 note in a pattern repeated 4 times by the pattern track plays on its 1st and 3rd time");
            // locks travel with the note to the synth
            Sequence l;
            TrackEvent ln = base; ln.a = 60; ln.locks[0] = {uint8_t(ModSlot::Cutoff), 50};
            l.tracks[0] = {ln};
            SongPlayer pl3; auto tl3 = SongPlayer::build(l); pl3.setTimeline(tl3, false); pl3.play();
            std::vector<SeqEvent> out3; pl3.process(4800, 48000, 120, out3);
            bool carried = false; for (const auto& e : out3) carried = carried || (e.kind == SeqEvent::NoteOn && e.locks[0].dest == ModSlot::Cutoff && e.locks[0].amount == 50);
            check(carried, "a step's parameter locks reach the synth with its note-on");
            Sequence back5;
            q.tracks[0][0].locks[1] = {uint8_t(ModSlot::Pan), -40};
            const auto b5 = serialize(q);
            check(b5[4] == 5 && deserialize(b5, back5) && back5.tracks[0][0].cond == TrackEvent::Every && back5.tracks[0][0].condB == 2
                  && back5.tracks[0][3].condA == 2 && back5.tracks[0][3].condB == 3 && back5.tracks[0][4].cond == TrackEvent::NotPre
                  && back5.tracks[0][0].locks == q.tracks[0][0].locks, "sessions keep each note's condition and locks (format 5)");
        }
        // storage and export
        Sequence back;
        check(deserialize(serialize(c), back) && back.tracks[0][0].chance == 50 && back.tracks[0][0].ratchet == 2 && back.tracks[0][1].chance == 100,
              "sessions keep each note's chance and ratchets");
        check(serialize(q)[4] == 2 && serialize(Sequence())[4] == 1, "the session format only changes when a note uses them (older Evenkeels read the rest)");
        const auto midi = toMidiFile(q);
        int noteOns = 0;
        for (size_t i = 0; i + 2 < midi.size(); ++i) if ((midi[i] & 0xF0) == 0x90 && midi[i + 1] == 60 && midi[i + 2] == 100) ++noteOns;
        check(noteOns == 4, "the MIDI file has the ratchet's four notes");
    }

    // ---- pattern names ----
    {
        Sequence q;
        q.patterns[2].bars = 1; q.patterns[2].name = "Verse groove";
        q.patterns[40].name = "Fill";
        Sequence back;
        const auto b = serialize(q);
        check(b[4] == 3 && deserialize(b, back) && back.patterns[2].name == "Verse groove" && back.patterns[40].name == "Fill" && back.patterns[0].name.empty(),
              "sessions keep pattern names");
        TrackEvent n; n.kind = TrackEvent::Note; n.a = 60; n.b = 90; n.gate = 24; n.chance = 40;
        q.patterns[2].events.push_back(n);
        check(deserialize(serialize(q), back) && back.patterns[2].events.at(0).chance == 40 && back.patterns[2].name == "Verse groove", "... together with note chances");
    }

    // ---- step grid editing ----
    {
        Pattern p; p.bars = 1;
        check(setStep(p, 36, 0, 24, true, 110) && setStep(p, 36, 48, 24, true, 90) && setStep(p, 38, 24, 24, true, 100), "steps go on");
        check(!setStep(p, 36, 0, 24, true, 50) && p.events.size() == 3, "a step that's already on stays as it is");
        check(p.events[0].tick == 0 && p.events[1].tick == 24 && p.events[2].tick == 48 && p.events[0].gate == 24 && p.events[0].b == 110, "notes in time order, one step long, at their velocity");
        TrackEvent off; off.kind = TrackEvent::Note; off.a = 42; off.b = 80; off.tick = 77; off.gate = 10; p.events.push_back(off); sortEvents(p.events);
        bool grid = true;
        check(findStepNote(p, 42, 72, 24, &grid) >= 0 && !grid, "a note between steps shows in its step, marked off the grid");
        check(setStep(p, 42, 72, 24, false, 0) && findStepNote(p, 42, 72, 24) < 0, "turning the step off removes it");
        check(setStep(p, 36, 0, 24, false, 0) && findStepNote(p, 36, 48, 24) >= 0 && p.events.size() == 2, "turning one step off leaves the others");
    }
    std::printf("%s\n", fails ? "FAILURES" : "all sequencer tests passed");
    return fails ? 1 : 0;
}
