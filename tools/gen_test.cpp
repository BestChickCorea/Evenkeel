// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
// Evenkeel - checks the song generator: every genre at every length makes a whole, playable song (notes in range and
// in the song, in key, drums chained to the song's length), the same settings give the same song, Mutate keeps the
// shape and changes the notes, kept parts stay, and the FX it sets up exist. `--mid DIR` writes each genre as a MIDI file.
#include "../core/SongGen.h"
#include "../core/FxRack.h"
#include "../core/EvenkeelBank.h"
#include "../core/PartRack.h"
#include <cstdio>
#include <set>
#include <string>

using namespace evk;
static int fails = 0;
static void check(bool ok, const std::string& what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str()); fails += !ok; }

static int notes(const std::vector<TrackEvent>& t) { int n = 0; for (auto& e : t) n += e.kind == TrackEvent::Note; return n; }
static const int kTrack[GenNumRoles] = {-1, 1, 2, 3, 0, 4, 5, 10};
static const int kModes[7][7] = {{0, 2, 4, 5, 7, 9, 11}, {0, 2, 3, 5, 7, 8, 10}, {0, 2, 3, 5, 7, 9, 10}, {0, 1, 3, 5, 7, 8, 10},
                                 {0, 2, 4, 5, 7, 9, 10}, {0, 2, 3, 5, 7, 8, 11}, {0, 2, 4, 6, 7, 9, 11}};

int main(int argc, char** argv) {
    std::string midDir;
    for (int i = 1; i + 1 < argc; ++i) if (std::string(argv[i]) == "--mid") midDir = argv[i + 1];
    const auto& genres = genGenres();
    check(genres.size() >= 12, "at least a dozen genres (" + std::to_string(genres.size()) + ")");
    Sequence empty;
    auto ident = [](int k) { return k; };
    bool allWhole = true, allInRange = true, allInKey = true, allChained = true, allFx = true, allSum = true;
    std::string why;
    for (int g = 0; g < int(genres.size()); ++g)
        for (int len = 0; len < 3; ++len)
            for (uint32_t seed : {1u, 77u, 4242u}) {
                GenSettings s; s.genre = g; s.length = len; s.seed = seed; s.detailSeed = seed * 3 + 1;
                s.density = int(seed % 100); s.weirdness = int((seed * 7) % 100);
                const auto r = generateSong(s, empty, ident);
                auto plain = r.seq;                      // (the notes as written: humanize moves them as they play)
                for (auto& c : plain.clips) c.pattern.humanize = Humanize();
                const auto q = plain.withBlocks();
                int bars = 0; for (auto& sec : r.sections) bars += sec.second;
                const uint32_t end = uint32_t(bars) * 384;
                const std::string tag = genres[size_t(g)].name + " len " + std::to_string(len) + " seed " + std::to_string(seed);
                if (bars < 32 || q.barsMin != bars) { allWhole = false; why += tag + ": bars " + std::to_string(bars) + "; "; }
                if (r.summary.empty()) allSum = false;
                for (int ro = 1; ro < GenNumRoles; ++ro) {
                    if (!r.used[size_t(ro)]) continue;
                    const auto& t = q.tracks[size_t(kTrack[ro])];
                    if (notes(t) == 0 && ro != GenPerc && !r.clockPlays[size_t(ro)]) { allWhole = false; why += tag + ": no " + genRoleName(ro) + "; "; }
                    for (auto& e : t) {
                        if (e.kind != TrackEvent::Note) continue;
                        if (e.tick >= end || e.tick + e.gate > end || e.gate == 0 || e.b == 0) { allInRange = false; why += tag + " " + genRoleName(ro) + " out of the song; "; break; }
                        const bool lowOk = ro == GenBass ? (e.a >= 24 && e.a <= 64) : (e.a >= 40 && e.a <= 100);
                        if (ro != GenPerc && !lowOk) { allInRange = false; why += tag + " " + genRoleName(ro) + " key " + std::to_string(e.a) + "; "; break; }
                        if (ro == GenChords || ro == GenPad || ro == GenArp || ro == GenLead || ro == GenCounter) {
                            const int pcl = ((e.a - r.root) % 12 + 12) % 12;
                            bool in = false; for (int d : kModes[r.scale]) in = in || d == pcl;
                            if (!in) { allInKey = false; why += tag + " " + genRoleName(ro) + " off the scale; "; break; }
                        }
                    }
                }
                if (r.used[GenDrums]) {                 // drum blocks on part 10 from bar 1 to the end, one after another
                    int bar = 1;
                    for (const auto& b : r.seq.blocks) {
                        const auto& c = r.seq.clips[size_t(b.clip)];
                        if (c.part != 9) continue;
                        if (b.startBar == bar) bar += b.bars;
                    }
                    if (bar != bars + 1 || !r.seq.chain.empty()) { allChained = false; why += tag + ": the drum blocks reach bar " + std::to_string(bar) + "; "; }
                }
                for (int b = 0; b < 6; ++b)
                    for (auto& sl : r.fx[size_t(b)].slot) {
                        if (sl.preset.empty()) continue;
                        bool found = false;
                        for (auto& p : fxPresets()) found = found || (p.name == sl.preset && p.type == sl.type);
                        if (!found) { allFx = false; why += tag + ": no preset " + sl.preset + "; "; }
                    }
            }
    if (!why.empty()) std::printf("      %s\n", why.substr(0, 1500).c_str());
    check(allWhole, "every genre, length and seed makes a whole song with every part it uses playing");
    check(allInRange, "every note starts and ends inside the song, in its part's register");
    check(allInKey, "chords, pad, arpeggio, lead and counter melody stay in the song's key");
    check(allChained, "the drums are blocks on part 10 for exactly the song's length");
    check(allFx, "every FX preset it picks exists");
    check(allSum, "it says what it made");

    // the same settings, the same song; another seed, another song
    GenSettings a; a.genre = 3; a.seed = 99; a.detailSeed = 5;
    const auto r1 = generateSong(a, empty, ident), r2 = generateSong(a, empty, ident);
    bool same = true;
    for (int t = 0; t < 15; ++t) {
        const auto lx = r1.seq.withBlocks(), ly = r2.seq.withBlocks();
        const auto& x = lx.tracks[size_t(t)]; const auto& y = ly.tracks[size_t(t)];
        same = same && x.size() == y.size();
        for (size_t i = 0; same && i < x.size(); ++i) same = x[i].a == y[i].a && x[i].tick == y[i].tick && x[i].b == y[i].b;
    }
    check(same && r1.summary == r2.summary, "the same settings make the same song");
    GenSettings b = a; b.seed = 100; b.detailSeed = 6;
    const auto r3 = generateSong(b, empty, ident);
    check(r3.summary != r1.summary || notes(r3.seq.withBlocks().tracks[0]) != notes(r1.seq.withBlocks().tracks[0]), "another seed makes another song");
    // Mutate: a new detail seed keeps the tempo, key, sections and chords, and changes the notes
    GenSettings m = a; m.detailSeed = 6;
    const auto r4 = generateSong(m, empty, ident);
    bool differs = false;
    for (int t = 0; t < 15; ++t) {
        const auto lx = r1.seq.withBlocks(), ly = r4.seq.withBlocks();
        const auto& x = lx.tracks[size_t(t)]; const auto& y = ly.tracks[size_t(t)];
        if (x.size() != y.size()) { differs = true; break; }
        for (size_t i = 0; i < x.size(); ++i) if (x[i].a != y[i].a || x[i].tick != y[i].tick) { differs = true; break; }
    }
    std::printf("      %s\n      mutated: %s\n", r1.summary.c_str(), r4.summary.c_str());
    check(r4.tempo == r1.tempo && r4.root == r1.root && r4.progression == r1.progression && r4.sections == r1.sections,
          "Mutate keeps the tempo, key, sections and chords");
    check(differs, "and changes the notes");
    // keep: the bass that's there stays
    GenSettings k = b; k.keep[GenBass] = true; k.keep[GenDrums] = true;
    const auto r5 = generateSong(k, r1.seq, ident);
    check(notes(r5.seq.withBlocks().tracks[1]) == notes(r1.seq.withBlocks().tracks[1])
          && notes(r5.seq.withBlocks().tracks[9]) >= notes(r1.seq.withBlocks().tracks[9]) / 2, "kept parts (bass, drums) stay as they were");
    // dials: tempo, key
    GenSettings d = a; d.tempo = 101; d.key = 7;
    const auto r6 = generateSong(d, empty, ident);
    check(r6.tempo == 101 && r6.root == 7 && r6.seq.tempo == 101, "a chosen tempo and key are used");
    // density changes how busy it is
    GenSettings lo = a, hi = a; lo.density = 5; hi.density = 95;
    int nl = 0, nh = 0;
    for (auto& t : generateSong(lo, empty, ident).seq.withBlocks().tracks) nl += notes(t);
    for (auto& t : generateSong(hi, empty, ident).seq.withBlocks().tracks) nh += notes(t);
    std::printf("      notes at density 5: %d; at 95: %d\n", nl, nh);
    check(nh > nl * 1.3, "higher density, busier song");
    // weirdness brings in chance, ratchets and the FX lanes
    GenSettings w0 = a, w1 = a; w0.weirdness = 0; w1.weirdness = 100;
    auto strange = [](const GenResult& r) { int n = 0; for (auto& t : r.seq.withBlocks().tracks) for (auto& e : t) n += e.chance < 100 || e.ratchet > 1;
                                            for (auto& p : r.seq.patterns) for (auto& e : p.events) n += e.chance < 100 || e.ratchet > 1; return n; };
    const auto rw0 = generateSong(w0, empty, ident), rw1 = generateSong(w1, empty, ident);
    std::printf("      notes with chance or ratchets: weirdness 0 %d, 100 %d; routes %zu and %zu\n", strange(rw0), strange(rw1), rw0.routes.size(), rw1.routes.size());
    check(strange(rw1) > strange(rw0) + 10 && rw1.routes.size() > rw0.routes.size(), "weirdness brings in chance, ratchets and FX lanes");

    // ---- blocks: a clip repeats through its block, its repeats counted song-wide, and blocks survive a session ----
    {
        Sequence q;
        Clip c; c.part = 4; c.pattern.bars = 1;
        TrackEvent e; e.tick = 96; e.a = 60; e.b = 100; e.gate = 48; c.pattern.events.push_back(e);
        TrackEvent f = e; f.tick = 0; f.a = 64; f.cond = TrackEvent::First; c.pattern.events.push_back(f);
        q.clips.push_back(c);
        q.blocks.push_back({0, 3, 4});                       // bars 3-6
        q.blocks.push_back({0, 9, 2});                       // bars 9-10
        q.sections.push_back({"Verse", 3, 4});
        const auto laid = q.withBlocks();
        const auto& t = laid.tracks[4];
        bool ok = notes(t) == 12 && laid.blocks.empty();
        int firsts = 0;
        for (auto& x : t) { if (x.a == 60) ok = ok && (x.tick % 384) == 96; if (x.cond == TrackEvent::First && x.occ == 0) ++firsts; }
        ok = ok && t.front().tick == q.barStart(3) && t.back().tick == q.barStart(10) + 96 && t.back().occN == 6;
        check(ok && firsts == 1, "a block repeats its clip over its bars, at its bar, counting the clip's repeats through the song");
        check(q.lengthBars() == 10, "the song is as long as its last block");
        Sequence back;
        const bool round = deserialize(serialize(q), back);
        check(round && back.clips.size() == 1 && back.blocks.size() == 2 && back.blocks[1].startBar == 9 && back.sections.size() == 1
              && back.sections[0].name == "Verse" && back.clips[0].part == 4 && back.clips[0].pattern.events.size() == 2
              && back.clips[0].pattern.events[1].cond == TrackEvent::First, "clips, blocks and sections come back from a session");
        Sequence taken; taken.tracks[4].push_back(e); taken.channel[4] = 7;   // track 5 plays another part: an empty track takes part 5's blocks
        taken.clips = q.clips; taken.blocks = q.blocks;
        const auto l2 = taken.withBlocks();
        int at = -1; for (int k = 0; k < 15; ++k) if (k != 4 && notes(l2.tracks[size_t(k)]) == 12) at = k;
        check(at >= 0 && l2.channel[size_t(at)] == 4 && notes(l2.tracks[4]) == 1, "a part whose track plays something else gets an empty track for its blocks");
        GenSettings gs2; gs2.genre = 0; gs2.seed = 5; gs2.detailSeed = 9;
        const auto gr = generateSong(gs2, empty, ident);
        std::printf("      House: %zu clips in %zu blocks, %zu sections\n", gr.seq.clips.size(), gr.seq.blocks.size(), gr.seq.sections.size());
        check(!gr.seq.blocks.empty() && gr.seq.sections.size() == gr.sections.size() && gr.seq.clips.size() < gr.seq.blocks.size(),
              "a generated song is laid out as blocks under its sections, choruses sharing their clips");
    }

    // ---- editing the song as blocks: sections duplicated, moved and deleted with everything in them ----
    {
        GenSettings gs3; gs3.genre = 4; gs3.seed = 21; gs3.detailSeed = 22;   // synth-pop: verse, chorus ...
        auto q = generateSong(gs3, empty, ident).seq;
        const auto notesOf = [](const Sequence& x) { int n = 0; for (auto& t : x.withBlocks().tracks) n += notes(t); return n; };
        const int bars0 = q.lengthBars(), n0 = notesOf(q);
        const auto s1 = q.sections[1];                       // the first verse
        sectionDuplicate(q, 1);
        check(q.lengthBars() == bars0 + s1.bars && q.sections.size() == 9 && q.sections[2].name == s1.name && q.sections[2].startBar == s1.startBar + s1.bars,
              "Duplicate section: a copy right after it, the song longer by its bars");
        const int n1 = notesOf(q);
        check(n1 > n0, "and the copy plays its blocks");
        sectionDelete(q, 2);
        check(q.lengthBars() == bars0 && notesOf(q) == n0, "Delete section takes its bars and everything in them away");
        const std::string a = q.sections[1].name, b = q.sections[2].name;
        const bool moved = sectionMove(q, 1, 1);
        check(moved && q.sections[1].name == b && q.sections[2].name == a && q.lengthBars() == bars0 && notesOf(q) == n0,
              "Move section swaps it with the next one, keeping every note");
        Sequence c; c.channel[15] = 9;
        c.patterns[0].bars = 1; c.patterns[0].events.push_back(TrackEvent{}); c.patterns[0].events[0].a = 36; c.patterns[0].events[0].b = 100; c.patterns[0].events[0].gate = 10;
        c.patterns[1].bars = 2; c.patterns[1].events = c.patterns[0].events;
        c.chain = {{ChainStep::RepeatBegin, 0}, {ChainStep::Play, 1}, {ChainStep::RepeatEnd, 4}, {ChainStep::Play, 2}};
        const int made = chainToBlocks(c);
        check(made == 2 && c.chain.empty() && c.clips.size() == 2 && c.blocks[0].bars == 4 && c.blocks[1].startBar == 5 && c.clips[0].part == 9,
              "the pattern track's chain turns into blocks on its part");
    }

    // ---- automation: a controller lane becomes controller events on its part; lanes survive a session ----
    {
        Sequence q;
        AutoLane l; l.target = "cc:3:11"; l.points = {{0, 0.0f}, {384, 1.0f}};
        q.automation.push_back(l);
        AutoLane m; m.target = "fx1ret"; m.points = {{0, 0.25f}, {768, 0.75f}};
        q.automation.push_back(m);
        check(std::abs(m.valueAt(384) - 0.5f) < 1e-4f && m.valueAt(-5) == 0.25f && m.valueAt(5000) == 0.75f, "a lane's value runs in straight lines between its points");
        const auto laid = q.withBlocks();
        int ccs = 0, first = -1, last = -1; uint32_t lastTick = 0;
        for (auto& e : laid.tracks[3]) if (e.kind == TrackEvent::Control && e.a == 11) { ++ccs; if (first < 0) first = e.b; last = e.b; lastTick = e.tick; }
        check(ccs >= 20 && first == 0 && last == 127 && lastTick <= 384 && laid.automation.empty(), "a controller lane plays as controller events on its part (a rising expression here)");
        Sequence back;
        check(deserialize(serialize(q), back) && back.automation.size() == 2 && back.automation[1].target == "fx1ret"
              && std::abs(back.automation[1].points[1].value - 0.75f) < 1e-3f && back.automation[1].points[1].tick == 768, "automation lanes come back from a session");
    }

    // ---- the SY77's factory presets: every one has a stand-in among Evenkeel's own voices ----
    {
        DiskImage b; std::string e;
        bool ok = DiskImage::parse(bank::make(), b, e);
        int found = 0; std::string missing;
        for (int bk = 1; bk <= 2; ++bk)
            for (int n = 1; n <= 64; ++n) {
                if (PartRack::standInFor(b, bk, n) >= 0) ++found;
                else missing += bank::factoryPresetName(bk, n) + " -> " + bank::presetStandInName(bk, n) + "; ";
            }
        if (!missing.empty()) std::printf("      no stand-in: %s\n", missing.c_str());
        check(ok && found == 128 && bank::factoryPresetName(1, 1) == "GrandPiano" && bank::factoryPresetName(2, 63) == "Drum 1",
              "all 128 factory presets (P1, P2) have a stand-in of the same kind among Evenkeel's voices");
    }

    // what it uses besides notes: Clockwork switched by sections, humanize, levels of its own; and the twelve-bar blues
    {
        int withClock = 0, withHuman = 0, lanesOk = 0, levelsOk = 0, genresN = int(genres.size());
        bool bluesOk = false;
        std::string why2;
        for (int g = 0; g < genresN; ++g) {
            GenSettings s; s.genre = g; s.seed = 11; s.detailSeed = 12; s.density = 70; s.weirdness = 30;
            const auto r = generateSong(s, empty, ident);
            bool clock = false, run = false;
            for (const auto& [id, v] : r.clock) { if (id.size() > 2 && (id.substr(id.size() - 2) == "on" || id.substr(id.size() - 2) == "On") && v > 0.5f) clock = true; if (id == "euRun" && v == 1) run = true; }
            if (clock && run) ++withClock;
            else if (!r.clock.empty()) why2 += genres[size_t(g)].name + ": Clockwork set up but not running; ";
            bool lanesFine = true;
            for (const auto& l : r.seq.automation)
                if (l.target.find(':') == std::string::npos && l.target.find("fx") != 0) {      // a Clockwork switch
                    for (size_t i = 1; i < l.points.size(); ++i) if (l.points[i].tick < l.points[i - 1].tick) lanesFine = false;
                    for (const auto& pt : l.points) if (pt.value != 0 && pt.value != 1) lanesFine = false;
                }
            lanesOk += lanesFine;
            for (const auto& c : r.seq.clips) if (c.pattern.humanize.any()) { ++withHuman; break; }
            bool lv = true;
            for (int ro = 0; ro < GenNumRoles; ++ro) if (r.used[size_t(ro)] && (r.level[size_t(ro)] < 60 || r.level[size_t(ro)] > 127)) lv = false;
            levelsOk += lv;
            if (genres[size_t(g)].name == "Blues") {
                bluesOk = !r.sections.empty();
                for (size_t k = 1; k + 1 < r.sections.size(); ++k) bluesOk = bluesOk && r.sections[k].second % 12 == 0;
            }
        }
        if (!why2.empty()) std::printf("      %s\n", why2.c_str());
        std::printf("      %d of %d genres use Clockwork, %d humanize\n", withClock, genresN, withHuman);
        check(withClock >= 15 && why2.empty(), "the genres that use Clockwork set it up and running");
        check(lanesOk == genresN, "Clockwork's section switches are clean on/off steps in order");
        check(withHuman >= 15, "the genres played by people are humanized");
        check(levelsOk == genresN, "every part it plays on gets a sensible level");
        check(bluesOk, "the blues comes in twelve-bar choruses");
        check(genresN >= 45, "a lot more genres (" + std::to_string(genresN) + ")");
    }

    // any combination of parts: only drums, only chords, drums and chords, every genre
    {
        bool ok = true; std::string why3;
        const std::vector<std::vector<int>> combos = {{GenDrums}, {GenChords}, {GenDrums, GenChords}, {GenBass, GenLead}};
        for (int g = 0; g < int(genres.size()); ++g)
            for (const auto& want : combos) {
                GenSettings s; s.genre = g; s.seed = 21; s.detailSeed = 22; s.density = 80;
                s.make.fill(false);
                for (int r : want) s.make[size_t(r)] = true;
                const auto r = generateSong(s, empty, ident);
                for (int ro = 0; ro < GenNumRoles; ++ro) {
                    const bool asked = std::find(want.begin(), want.end(), ro) != want.end();
                    if (r.used[size_t(ro)] && !asked) { ok = false; why3 += genres[size_t(g)].name + ": " + genRoleName(ro) + " made unasked; "; }
                }
                for (const auto& c : r.seq.clips) {
                    bool asked = false;
                    for (int ro : want) asked = asked || (ro == GenDrums ? c.part == 9 : ro == GenPerc ? c.part == 10 : c.part == std::array<int, 8>{9, 1, 2, 3, 0, 4, 5, 10}[size_t(ro)]);
                    if (!asked) { ok = false; why3 += genres[size_t(g)].name + ": a clip on part " + std::to_string(c.part + 1) + "; "; break; }
                }
            }
        if (!why3.empty()) std::printf("      %s\n", why3.substr(0, 800).c_str());
        GenSettings d; d.genre = 0; d.seed = 3; d.detailSeed = 4; d.make.fill(false); d.make[GenDrums] = true;
        const auto onlyDrums = generateSong(d, empty, ident);
        GenSettings c = d; c.make.fill(false); c.make[GenChords] = true;
        const auto onlyChords = generateSong(c, empty, ident);
        check(ok && onlyDrums.used[GenDrums] && !onlyDrums.seq.blocks.empty() && onlyChords.used[GenChords] && !onlyChords.used[GenDrums],
              "only the parts asked for: a drum beat alone, a chord progression alone, or any mix");
    }

    // a table of what each genre makes
    for (int g = 0; g < int(genres.size()); ++g) {
        GenSettings s; s.genre = g; s.seed = 7; s.detailSeed = 8;
        const auto r = generateSong(s, empty, ident);
        std::printf("      %-16s", genres[size_t(g)].name.c_str());
        const auto laid = r.seq.withBlocks();
        for (int ro = 1; ro < GenNumRoles; ++ro) if (r.used[size_t(ro)]) std::printf(" %s %d", genRoleName(ro), notes(laid.tracks[size_t(kTrack[ro])]));
        int dn = 0; for (auto& p : r.seq.patterns) dn += int(p.events.size());
        std::printf(" | drums %d in %zu chain steps | %zu clips in %zu blocks\n", dn, r.seq.chain.size(), r.seq.clips.size(), r.seq.blocks.size());
        if (!midDir.empty()) {
            auto bytes = toMidiFile(laid);
            std::string fn = midDir + "/" + genres[size_t(g)].name + ".mid";
            for (auto& c : fn) if (c == ' ' || c == '&') c = '_';
            if (FILE* f = std::fopen(fn.c_str(), "wb")) { std::fwrite(bytes.data(), 1, bytes.size(), f); std::fclose(f); }
        }
    }
    {
        // dynamics: the dance styles pump (bass and pads keyed on the drums' lows), the gentle ones don't; every song is limited
        auto genre = [&](const char* name) { for (size_t i = 0; i < genGenres().size(); ++i) if (genGenres()[i].name == name) return int(i); return 0; };
        Sequence empty;
        auto ident = [](int k) { return k; };
        GenSettings h; h.genre = genre("House"); h.seed = 5; h.detailSeed = 6;
        const auto rh = generateSong(h, empty, ident);
        const auto& bass = rh.comp[size_t(rh.part[GenBass])];
        const auto& pad = rh.comp[size_t(rh.part[GenPad])];
        const auto& drums = rh.comp[size_t(rh.part[GenDrums])];
        std::printf("      House: bass compressor keyed on part %d (filter %d), %.0f:1 at %.0f dB, release %.0f ms; drums %.0f:1; master limit +%.0f dB\n",
                    bass.key + 1, bass.keyFilter, bass.ratio, bass.threshold, bass.release, drums.ratio, rh.master.drive);
        check(bass.on && bass.key == rh.part[GenDrums] && bass.keyFilter == 1 && (!rh.used[GenPad] || (pad.on && pad.key == rh.part[GenDrums])),
              "House pumps: the bass and pads duck under the kick (a sidechain on the drums' lows)");
        check(drums.on && drums.key == -1 && rh.master.comp && rh.master.limit && rh.master.ceiling <= -1, "its drums compressed, the master glued and limited");
        bool said = false; for (const auto& f : rh.features) said = said || f.find("sidechain pump") != std::string::npos;
        check(said, "and the summary says so");
        GenSettings b = h; b.genre = genre("Bossa nova");
        const auto rb = generateSong(b, empty, ident);
        bool anyKey = false; for (const auto& c : rb.comp) anyKey = anyKey || (c.on && c.key >= 0);
        check(!anyKey && rb.master.limit && rb.master.drive < rh.master.drive, "Bossa nova: no pump, a gentler master");
        check(rh.master.lowCut >= 20 && rh.master.bassMono == 120 && rb.master.bassMono == 0 && rb.master.saturation == 1,
              "the master EQ cuts the rumble; House keeps its bass in mono, Bossa nova gets tube warmth");
        GenSettings k = h; k.keep[GenBass] = true;
        Sequence cur = rh.seq;
        const auto rk = generateSong(k, cur, ident);
        check(!rk.comp[size_t(rk.part[GenBass])].on, "a kept part's compressor is left as it is");
    }
    // tone, movement and expression
    {
        auto genre = [&](const char* name) { for (size_t i = 0; i < genGenres().size(); ++i) if (genGenres()[i].name == name) return int(i); return 0; };
        auto lockSum = [](const GenResult& r, int dest) { long n = 0; for (const auto& c : r.seq.clips) for (const auto& e : c.pattern.events)
                                                             for (const auto& l : e.locks) if (l.dest == dest) n += l.amount; return n; };
        auto count = [](const GenResult& r, TrackEvent::Kind k, int cc = -1) { int n = 0; for (const auto& c : r.seq.clips) for (const auto& e : c.pattern.events)
                                                             n += e.kind == k && (cc < 0 || e.a == cc); return n; };
        GenSettings t; t.genre = genre("Synthwave"); t.seed = 5; t.detailSeed = 6; t.movement = 0; t.expression = 0;
        GenSettings bright = t, dark = t; bright.tone = 40; dark.tone = -40;
        const auto r0 = generateSong(t, empty, ident), rb = generateSong(bright, empty, ident), rd = generateSong(dark, empty, ident);
        check(lockSum(r0, ModSlot::Cutoff) == 0 && lockSum(rb, ModSlot::Cutoff) > 0 && lockSum(rd, ModSlot::Cutoff) < 0, "Tone: as voiced leaves the filters alone; brighter opens them, darker closes them");
        bool noMatrix = true; for (const auto& m : r0.matrix) noMatrix = noMatrix && m.isDefault();
        check(noMatrix && count(r0, TrackEvent::Bend) == 0 && count(r0, TrackEvent::Control, 1) == 0, "Movement and Expression at 0: no matrices, bends or wheel");
        GenSettings mv = t; mv.movement = 80;
        const auto rm = generateSong(mv, empty, ident);
        check(!rm.matrix[GenPad].isDefault() || !rm.used[GenPad], "Movement: the pad gets a breathing filter");
        GenSettings ds = mv; ds.genre = genre("Dubstep");
        const auto rds = generateSong(ds, empty, ident);
        bool wob = false; for (const auto& sl : rds.matrix[GenBass].slot) wob = wob || (sl.source == ModSlot::Lfo3 && sl.dest == ModSlot::Cutoff);
        check(wob || !rds.used[GenBass], "Dubstep: a wobble bass (Tempo LFO on the filter)");
        GenSettings tr = mv; tr.genre = genre("Trance");
        const auto rt = generateSong(tr, empty, ident);
        bool gate = false; for (const auto& sl : rt.matrix[GenChords].slot) gate = gate || sl.source == ModSlot::LaneA;
        check(gate || !rt.used[GenChords], "Trance: a trance gate on the chords");
        GenSettings bl = t; bl.genre = genre("Blues"); bl.expression = 100;
        const auto rbl = generateSong(bl, empty, ident);
        std::printf("      Blues, expression 100: %d bends, %d wheel moves\n", count(rbl, TrackEvent::Bend), count(rbl, TrackEvent::Control, 1));
        check(count(rbl, TrackEvent::Bend) > 0 && count(rbl, TrackEvent::Control, 1) > 0, "Expression: a played genre bends and brings in vibrato");
        // every bend returns to the centre before the clip ends, and the wheel to 0
        bool settles = true;
        for (const auto* rr : {&rbl, &rds, &rt})
            for (const auto& c : rr->seq.clips) {
                int lastBend = 8192, lastWheel = 0;
                for (const auto& e : c.pattern.events) { if (e.kind == TrackEvent::Bend) lastBend = e.b << 7 | e.a; if (e.kind == TrackEvent::Control && e.a == 1) lastWheel = e.b; }
                if (lastBend != 8192 || lastWheel != 0) settles = false;
            }
        check(settles, "every clip leaves the bend centred and the wheel down");
        for (int g = 0; g < int(genres.size()); ++g) {    // and every genre still makes a whole song with them all up
            GenSettings x; x.genre = g; x.seed = 9; x.detailSeed = 10; x.movement = 100; x.expression = 100; x.tone = 50;
            const auto rx = generateSong(x, empty, ident);
            if (rx.summary.empty()) { check(false, genres[size_t(g)].name + " with everything up"); break; }
        }
    }
    std::printf("%s\n", fails ? "FAILURES" : "all generator tests passed");
    return fails ? 1 : 0;
}
