// SPDX-License-Identifier: AGPL-3.0-or-later
#include "DawExport.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>

namespace evk::dawx {
namespace {
void vlq(std::vector<uint8_t>& o, uint32_t v) {
    uint8_t b[5]; int n = 0;
    b[n++] = uint8_t(v & 0x7F);
    while ((v >>= 7) != 0) b[n++] = uint8_t(0x80 | (v & 0x7F));
    while (n > 0) o.push_back(b[--n]);
}
void be32(std::vector<uint8_t>& o, uint32_t v) { for (int i = 3; i >= 0; --i) o.push_back(uint8_t(v >> (8 * i))); }
void be16(std::vector<uint8_t>& o, uint16_t v) { o.push_back(uint8_t(v >> 8)); o.push_back(uint8_t(v)); }

struct Raw { uint32_t tick; int order; std::vector<uint8_t> bytes; };

void meta(std::vector<Raw>& r, uint32_t tick, int order, uint8_t type, const std::string& text) {
    Raw x{tick, order, {0xFF, type}};
    vlq(x.bytes, uint32_t(text.size()));
    x.bytes.insert(x.bytes.end(), text.begin(), text.end());
    r.push_back(std::move(x));
}

void chunk(std::vector<uint8_t>& out, std::vector<Raw>& ev) {
    std::stable_sort(ev.begin(), ev.end(), [](const Raw& a, const Raw& b) { return a.tick != b.tick ? a.tick < b.tick : a.order < b.order; });
    std::vector<uint8_t> d;
    uint32_t last = 0;
    for (const auto& e : ev) { vlq(d, e.tick - last); last = e.tick; d.insert(d.end(), e.bytes.begin(), e.bytes.end()); }
    d.push_back(0); d.push_back(0xFF); d.push_back(0x2F); d.push_back(0);
    out.insert(out.end(), {'M', 'T', 'r', 'k'});
    be32(out, uint32_t(d.size()));
    out.insert(out.end(), d.begin(), d.end());
}

uint32_t clockOf(double tick) { return uint32_t(std::max(0.0, std::llround(tick) * 1.0)); }

std::string num(double v) {
    char b[40];
    std::snprintf(b, sizeof b, "%.6f", v);
    std::string s(b);
    while (s.size() > 1 && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.push_back('0');
    return s;
}
} // namespace

std::string xmlEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        switch (c) {
            case '&': o += "&amp;"; break;
            case '<': o += "&lt;"; break;
            case '>': o += "&gt;"; break;
            case '"': o += "&quot;"; break;
            case '\'': o += "&apos;"; break;
            default: if (uint8_t(c) >= 0x20 || c == '\n' || c == '\t') o += c;
        }
    }
    return o;
}

std::vector<uint8_t> midiFile(const Song& song, const std::vector<Track>& tracks) {
    std::vector<uint8_t> out = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1};
    be16(out, uint16_t(1 + tracks.size()));
    be16(out, uint16_t(song.ppq));
    std::vector<Raw> head;
    meta(head, 0, 0, 0x03, song.name.empty() ? std::string("Evenkeel") : song.name);
    double lastBpm = -1;
    for (const auto& [tick, bpm] : song.tempo) {
        if (std::abs(bpm - lastBpm) < 0.005) continue;
        lastBpm = bpm;
        const uint32_t us = uint32_t(std::lround(60000000.0 / std::clamp(bpm, 10.0, 999.0)));
        head.push_back({clockOf(tick), 1, {0xFF, 0x51, 0x03, uint8_t(us >> 16), uint8_t(us >> 8), uint8_t(us)}});
    }
    for (const auto& m : song.meters) {
        int d = 0; while ((1 << d) < m.unit && d < 7) ++d;
        head.push_back({m.tick, 1, {0xFF, 0x58, 0x04, uint8_t(m.beats), uint8_t(d), 24, 8}});
    }
    for (const auto& [tick, name] : song.markers) meta(head, tick, 2, 0x06, name);
    chunk(out, head);
    for (const auto& t : tracks) {
        std::vector<Raw> ev;
        meta(ev, 0, 0, 0x03, t.name);
        const uint8_t ch = uint8_t(t.channel & 15);
        std::map<int, int> on;                                 // key -> notes sounding (each needs its off)
        for (const auto& e : t.events) {
            const uint32_t tk = clockOf(e.tick);
            switch (e.kind) {
                case 0: if (e.b > 0) { ev.push_back({tk, 2, {uint8_t(0x90 | ch), uint8_t(e.a & 127), uint8_t(std::clamp<int>(e.b, 1, 127))}}); ++on[e.a]; } break;
                case 1: if (on[e.a] > 0) { ev.push_back({tk, 1, {uint8_t(0x80 | ch), uint8_t(e.a & 127), 64}}); --on[e.a]; } break;
                case 2: ev.push_back({tk, 1, {uint8_t(0xB0 | ch), uint8_t(e.a & 127), uint8_t(e.b & 127)}}); break;
                case 3: ev.push_back({tk, 1, {uint8_t(0xE0 | ch), uint8_t(e.a & 127), uint8_t(e.b & 127)}}); break;
                case 5: ev.push_back({tk, 1, {uint8_t(0xD0 | ch), uint8_t(e.a & 127)}}); break;
                default: break;
            }
        }
        const uint32_t end = clockOf(song.endTick);
        for (auto& [key, n] : on)
            for (; n > 0; --n) ev.push_back({end, 1, {uint8_t(0x80 | ch), uint8_t(key & 127), 64}});
        chunk(out, ev);
    }
    return out;
}

std::vector<Note> notesOf(const Track& t, double endTick) {
    std::vector<Note> out;
    std::map<int, std::vector<size_t>> open;
    for (const auto& e : t.events) {
        if (e.kind == 0 && e.b > 0) { open[e.a].push_back(out.size()); out.push_back({e.tick, -1, e.a, e.b, t.channel}); }
        else if ((e.kind == 1 || (e.kind == 0 && e.b == 0)) && !open[e.a].empty()) {
            auto& n = out[open[e.a].front()];
            n.length = std::max(1.0, e.tick - n.tick);
            open[e.a].erase(open[e.a].begin());
        }
    }
    for (auto& n : out) if (n.length < 0) n.length = std::max(1.0, endTick - n.tick);
    return out;
}

double secondsAt(const Song& song, double tick) {
    double s = 0, at = 0, bpm = song.tempo.empty() ? 120.0 : song.tempo.front().second;
    for (const auto& [t, b] : song.tempo) {
        if (t >= tick) break;
        s += (t - at) / song.ppq * 60.0 / bpm;
        at = t; bpm = b;
    }
    return s + (tick - at) / song.ppq * 60.0 / bpm;
}

std::string projectXml(const Song& song, const std::vector<ProjectTrack>& tracks, const std::string& appVersion) {
    std::ostringstream o;
    int ids = 0;
    auto id = [&] { return "id" + std::to_string(ids++); };
    const double q = song.ppq;
    const double bpm0 = song.tempo.empty() ? 120.0 : song.tempo.front().second;
    const int beats0 = song.meters.empty() ? 4 : song.meters.front().beats, unit0 = song.meters.empty() ? 4 : song.meters.front().unit;
    const double endBeats = std::max(1.0, song.endTick / q);
    o << "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
    o << "<Project version=\"1.0\">\n";
    o << "  <Application name=\"Evenkeel\" version=\"" << xmlEscape(appVersion) << "\"/>\n";
    o << "  <Transport>\n";
    o << "    <Tempo unit=\"bpm\" value=\"" << num(bpm0) << "\" min=\"20.0\" max=\"666.0\" id=\"" << id() << "\" name=\"Tempo\"/>\n";
    o << "    <TimeSignature numerator=\"" << beats0 << "\" denominator=\"" << unit0 << "\" id=\"" << id() << "\"/>\n";
    o << "  </Transport>\n";
    o << "  <Structure>\n";
    const std::string master = "master", masterTrack = id();
    std::vector<std::string> trackIds;
    for (const auto& t : tracks) {
        const std::string tid = id(), cid = id();
        trackIds.push_back(tid);
        const bool audio = !t.audioPath.empty();
        o << "    <Track contentType=\"" << (audio ? "audio" : "notes") << "\" loaded=\"true\" id=\"" << tid << "\" name=\"" << xmlEscape(t.name)
          << "\" color=\"" << xmlEscape(t.color) << "\">\n";
        o << "      <Channel audioChannels=\"2\" destination=\"" << master << "\" role=\"regular\" solo=\"false\" id=\"" << cid << "\">\n";
        o << "        <Mute value=\"false\" id=\"" << id() << "\" name=\"Mute\"/>\n";
        o << "        <Pan unit=\"normalized\" value=\"0.5\" min=\"0.0\" max=\"1.0\" id=\"" << id() << "\" name=\"Pan\"/>\n";
        o << "        <Volume unit=\"linear\" value=\"1.0\" min=\"0.0\" max=\"2.0\" id=\"" << id() << "\" name=\"Volume\"/>\n";
        o << "      </Channel>\n";
        o << "    </Track>\n";
    }
    o << "    <Track contentType=\"audio notes\" loaded=\"true\" id=\"" << masterTrack << "\" name=\"Master\">\n";
    o << "      <Channel audioChannels=\"2\" role=\"master\" solo=\"false\" id=\"" << master << "\">\n";
    o << "        <Mute value=\"false\" id=\"" << id() << "\" name=\"Mute\"/>\n";
    o << "        <Pan unit=\"normalized\" value=\"0.5\" min=\"0.0\" max=\"1.0\" id=\"" << id() << "\" name=\"Pan\"/>\n";
    o << "        <Volume unit=\"linear\" value=\"1.0\" min=\"0.0\" max=\"2.0\" id=\"" << id() << "\" name=\"Volume\"/>\n";
    o << "      </Channel>\n";
    o << "    </Track>\n";
    o << "  </Structure>\n";
    o << "  <Arrangement id=\"" << id() << "\">\n";
    if (song.tempo.size() > 1) {
        o << "    <TempoAutomation unit=\"bpm\" id=\"" << id() << "\">\n";
        for (const auto& [t, b] : song.tempo) o << "      <RealPoint time=\"" << num(t / q) << "\" value=\"" << num(b) << "\" interpolation=\"hold\"/>\n";
        o << "    </TempoAutomation>\n";
    }
    if (!song.markers.empty()) {
        o << "    <Markers id=\"" << id() << "\">\n";
        for (const auto& [t, n] : song.markers) o << "      <Marker time=\"" << num(t / q) << "\" name=\"" << xmlEscape(n) << "\"/>\n";
        o << "    </Markers>\n";
    }
    o << "    <Lanes timeUnit=\"beats\" id=\"" << id() << "\">\n";
    for (size_t i = 0; i < tracks.size(); ++i) {
        const auto& t = tracks[i];
        o << "      <Lanes track=\"" << trackIds[i] << "\" id=\"" << id() << "\">\n";
        o << "        <Clips id=\"" << id() << "\">\n";
        if (!t.audioPath.empty()) {
            // the stem from the start: warp points where the tempo changes, so it lines up whatever the tempo does
            const double lenBeats = std::max(endBeats, 0.0);
            double seconds = t.audioSeconds, beatsLong = lenBeats;
            // how many beats the whole file covers (its tail after the song's end at the last tempo)
            const double endSec = secondsAt(song, song.endTick);
            const double lastBpm = song.tempo.empty() ? 120.0 : song.tempo.back().second;
            if (seconds > endSec) beatsLong = lenBeats + (seconds - endSec) * lastBpm / 60.0;
            o << "          <Clip time=\"0.0\" duration=\"" << num(beatsLong) << "\" playStart=\"0.0\" name=\"" << xmlEscape(t.name) << "\">\n";
            o << "            <Warps contentTimeUnit=\"seconds\" timeUnit=\"beats\" id=\"" << id() << "\">\n";
            o << "              <Audio algorithm=\"raw\" channels=\"2\" duration=\"" << num(seconds) << "\" sampleRate=\"" << t.sampleRate << "\" id=\"" << id() << "\">\n";
            o << "                <File path=\"" << xmlEscape(t.audioPath) << "\"/>\n";
            o << "              </Audio>\n";
            o << "              <Warp time=\"0.0\" contentTime=\"0.0\"/>\n";
            for (const auto& [tk, b] : song.tempo)
                if (tk > 0 && tk < song.endTick) o << "              <Warp time=\"" << num(tk / q) << "\" contentTime=\"" << num(secondsAt(song, tk)) << "\"/>\n";
            o << "              <Warp time=\"" << num(beatsLong) << "\" contentTime=\"" << num(seconds) << "\"/>\n";
            o << "            </Warps>\n";
            o << "          </Clip>\n";
        } else {
            o << "          <Clip time=\"0.0\" duration=\"" << num(endBeats) << "\" playStart=\"0.0\" name=\"" << xmlEscape(t.name) << "\">\n";
            o << "            <Notes id=\"" << id() << "\">\n";
            for (const auto& n : t.notes)
                o << "              <Note time=\"" << num(n.tick / q) << "\" duration=\"" << num(n.length / q) << "\" channel=\"" << n.channel << "\" key=\"" << n.key
                  << "\" vel=\"" << num(n.velocity / 127.0) << "\" rel=\"0.5\"/>\n";
            o << "            </Notes>\n";
            o << "          </Clip>\n";
        }
        o << "        </Clips>\n";
        o << "      </Lanes>\n";
    }
    o << "    </Lanes>\n";
    o << "  </Arrangement>\n";
    o << "</Project>\n";
    return o.str();
}

std::string metadataXml(const std::string& title, const std::string& comment) {
    std::ostringstream o;
    o << "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<MetaData>\n";
    o << "  <Title>" << xmlEscape(title) << "</Title>\n";
    o << "  <Comment>" << xmlEscape(comment) << "</Comment>\n";
    o << "</MetaData>\n";
    return o.str();
}

std::string sfz(const std::vector<Zone>& zones, const std::string& folder, double release) {
    std::ostringstream o;
    o << "// Made by Evenkeel: each region is one note of the voice, recorded\n";
    o << "<control>\ndefault_path=" << folder << "/\n\n<global>\nampeg_release=" << num(release) << "\n\n";
    for (const auto& z : zones)
        o << "<region> sample=" << z.file << " pitch_keycenter=" << z.root << " lokey=" << z.lo << " hikey=" << z.hi
          << " lovel=" << z.loVel << " hivel=" << z.hiVel << "\n";
    return o.str();
}

std::string decentSampler(const std::vector<Zone>& zones, const std::string& folder, double release) {
    std::ostringstream o;
    o << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<DecentSampler minVersion=\"1.0.0\">\n";
    o << "  <groups attack=\"0.0\" decay=\"0.0\" sustain=\"1.0\" release=\"" << num(release) << "\">\n    <group>\n";
    for (const auto& z : zones)
        o << "      <sample path=\"" << xmlEscape(folder + "/" + z.file) << "\" rootNote=\"" << z.root << "\" loNote=\"" << z.lo << "\" hiNote=\"" << z.hi
          << "\" loVel=\"" << z.loVel << "\" hiVel=\"" << z.hiVel << "\"/>\n";
    o << "    </group>\n  </groups>\n</DecentSampler>\n";
    return o.str();
}

} // namespace evk::dawx
