// SPDX-License-Identifier: AGPL-3.0-or-later
#include "PerformRig.h"
#include "VoiceFileDisk.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace evk::rig {
namespace {
constexpr double kPi = 3.14159265358979323846;
double rand01(int seed, long long i) {
    uint64_t x = uint64_t(uint32_t(seed)) * 0x9E3779B97F4A7C15ull ^ uint64_t(i) * 0xBF58476D1CE4E5B9ull;
    x ^= x >> 31; x *= 0x94D049BB133111EBull; x ^= x >> 29;
    return double(x >> 11) / double(1ull << 53);
}
float shaped(const Piece& p, float raw01) {
    const float lo = std::clamp(p.centre - p.depth / 2, 0.0f, 1.0f), hi = std::clamp(p.centre + p.depth / 2, 0.0f, 1.0f);
    return lo + (hi - lo) * std::clamp(raw01, 0.0f, 1.0f);
}
}

const char* kindName(int k) {
    static const char* n[] = {"Knob", "Fader", "Button", "Toggle", "XY pad", "LFO", "Random drift", "Envelope follower", "Step sequencer", "Scenes"};
    return k >= 0 && k < NumKinds ? n[k] : "?";
}
bool isMover(int k) { return k == Lfo || k == Drift || k == Follower || k == Steps; }
bool isControl(int k) { return k == Knob || k == Fader || k == Button || k == Toggle || k == XY; }
int defaultWidth(int k) { return k == XY ? 2 : k == Steps ? 4 : k == Scenes ? 4 : 1; }
int defaultHeight(int k) { return k == XY ? 2 : k == Fader ? 2 : 1; }
const char* lfoShapeName(int s) {
    static const char* n[] = {"Sine", "Triangle", "Saw up", "Saw down", "Square", "Random steps"};
    return s >= 0 && s < NumLfoShapes ? n[s] : "?";
}

int Rig::indexOf(int id) const { for (size_t i = 0; i < pieces.size(); ++i) if (pieces[i].id == id) return int(i); return -1; }
Piece* Rig::find(int id) { const int i = indexOf(id); return i >= 0 ? &pieces[size_t(i)] : nullptr; }
const Piece* Rig::find(int id) const { const int i = indexOf(id); return i >= 0 ? &pieces[size_t(i)] : nullptr; }
bool Rig::fits(int col, int row, int w, int h, int ignoreId) const {
    if (col < 0 || row < 0 || col + w > kCols) return false;
    for (const auto& p : pieces)
        if (p.id != ignoreId && col < p.col + p.w && p.col < col + w && row < p.row + p.h && p.row < row + h) return false;
    return true;
}
int Rig::rows() const { int r = 0; for (const auto& p : pieces) r = std::max(r, p.row + p.h); return r; }
int Rig::add(int kind) {
    if (int(pieces.size()) >= kMaxPieces || kind < 0 || kind >= NumKinds) return 0;
    Piece p;
    p.id = nextId++;
    p.kind = kind;
    p.w = defaultWidth(kind); p.h = defaultHeight(kind);
    int same = 1; for (const auto& q : pieces) same += q.kind == kind;
    p.name = std::string(kindName(kind)) + " " + std::to_string(same);
    if (kind == Drift) p.division = 3;              // 1 bar
    if (kind == Steps) { p.division = 11; for (int i = 0; i < kSteps; ++i) p.step[size_t(i)] = i % 2 ? 0.25f : 0.75f; }
    if (kind == XY) { p.value = p.valueY = 0.5f; }
    p.seed = p.id;
    for (int r = 0;; ++r) {
        for (int c = 0; c + p.w <= kCols; ++c)
            if (fits(c, r, p.w, p.h, 0)) { p.col = c; p.row = r; pieces.push_back(p); return p.id; }
        if (r > 64) return 0;
    }
}
void Rig::remove(int id) {
    pieces.erase(std::remove_if(pieces.begin(), pieces.end(), [&](const Piece& p) { return p.id == id; }), pieces.end());
    const std::string me = "piece:" + std::to_string(id);
    links.erase(std::remove_if(links.begin(), links.end(), [&](const Link& l) {
        return l.piece == id || l.target == me || l.target.rfind(me + ":", 0) == 0; }), links.end());
    for (auto& p : pieces)
        for (auto& s : p.scene) s.erase(std::remove_if(s.begin(), s.end(), [&](const Piece::Snap& x) { return x.id == id; }), s.end());
}

float moverValue(const Piece& p, double beat) {
    const double len = syncDivisionBeats(p.division) / std::clamp(double(p.rate), 0.25, 4.0);
    const double t = len > 0 ? beat / len : 0;
    switch (p.kind) {
        case Lfo: {
            const double ph = t - std::floor(t);
            float v = 0;
            switch (p.shape) {
                case Sine: v = float(0.5 - 0.5 * std::cos(2 * kPi * ph)); break;      // from the bottom
                case Triangle: v = float(ph < 0.5 ? ph * 2 : 2 - ph * 2); break;
                case SawUp: v = float(ph); break;
                case SawDown: v = float(1 - ph); break;
                case Square: v = ph < 0.5 ? 1.0f : 0.0f; break;
                default: v = float(rand01(p.seed, (long long) std::floor(t))); break;
            }
            return shaped(p, v);
        }
        case Drift: {                                       // smooth random: eased between a new point each period
            const double c = std::floor(t), f = t - c;
            const double a = rand01(p.seed, (long long) c), b = rand01(p.seed, (long long) c + 1);
            const double e = f * f * (3 - 2 * f);
            return shaped(p, float(a + (b - a) * e));
        }
        case Steps: {
            const int n = std::clamp(p.length, 1, kSteps);
            const long long k = (long long) std::floor(t);
            const int i = int(((k % n) + n) % n);
            float v = p.step[size_t(i)];
            if (p.glide) { const float nx = p.step[size_t((i + 1) % n)]; v += (nx - v) * float(t - std::floor(t)); }
            return shaped(p, v);
        }
        default: return p.value;
    }
}

float followerStep(float current, float level, float seconds, const Piece& p) {
    const float target = shaped(p, std::clamp(level, 0.0f, 1.0f));
    const float tc = target > current ? std::max(0.001f, p.attack) : std::max(0.001f, p.release);
    return current + (target - current) * (1.0f - std::exp(-seconds / tc));
}

std::vector<Piece::Snap> snapshot(const Rig& r) {
    std::vector<Piece::Snap> s;
    for (const auto& p : r.pieces) if (isControl(p.kind)) s.push_back({p.id, p.value, p.valueY});
    return s;
}

// ---- text: a line per piece, its steps, its scenes, then the links
std::string toText(const Rig& r) {
    std::ostringstream o;
    o << "rig 1 " << r.nextId << "\n";
    for (const auto& p : r.pieces) {
        o << "piece " << p.id << ' ' << p.kind << ' ' << p.col << ' ' << p.row << ' ' << p.w << ' ' << p.h << ' ' << p.value << ' ' << p.valueY
          << ' ' << p.shape << ' ' << p.division << ' ' << p.depth << ' ' << p.centre << ' ' << p.rate << ' ' << p.part << ' ' << p.attack
          << ' ' << p.release << ' ' << p.seed << ' ' << p.length << ' ' << (p.glide ? 1 : 0) << ' ' << p.glideSeconds << ' ' << p.name << "\n";
        o << "steps " << p.id;
        for (float v : p.step) o << ' ' << v;
        o << "\n";
        for (int k = 0; k < kMaxScenes; ++k) {
            if (p.scene[size_t(k)].empty()) continue;
            o << "scene " << p.id << ' ' << k;
            for (const auto& x : p.scene[size_t(k)]) o << ' ' << x.id << ' ' << x.v << ' ' << x.vy;
            o << "\n";
        }
    }
    for (const auto& l : r.links) o << "link " << l.piece << ' ' << l.out << ' ' << l.lo << ' ' << l.hi << ' ' << l.target << "\n";
    return o.str();
}

bool fromText(const std::string& text, Rig& out) {
    Rig r;
    std::istringstream in(text);
    std::string line;
    bool head = false;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        std::string kw;
        ls >> kw;
        if (kw == "rig") { int ver = 0; ls >> ver >> r.nextId; head = ver == 1; }
        else if (kw == "piece" && int(r.pieces.size()) < kMaxPieces) {
            Piece p; int glide = 0;
            ls >> p.id >> p.kind >> p.col >> p.row >> p.w >> p.h >> p.value >> p.valueY >> p.shape >> p.division >> p.depth >> p.centre >> p.rate
               >> p.part >> p.attack >> p.release >> p.seed >> p.length >> glide >> p.glideSeconds;
            if (!ls) return false;
            std::getline(ls, p.name);
            if (!p.name.empty() && p.name[0] == ' ') p.name.erase(0, 1);
            p.glide = glide != 0;
            p.kind = std::clamp(p.kind, 0, NumKinds - 1);
            p.division = std::clamp(p.division, 0, kSyncDivisions - 1);
            p.part = std::clamp(p.part, 0, 15);
            p.length = std::clamp(p.length, 1, kSteps);
            r.pieces.push_back(p);
        } else if (kw == "steps") {
            int id = 0; ls >> id;
            if (auto* p = r.find(id)) for (auto& v : p->step) { ls >> v; v = std::clamp(v, 0.0f, 1.0f); }
        } else if (kw == "scene") {
            int id = 0, k = 0; ls >> id >> k;
            if (auto* p = r.find(id); p != nullptr && k >= 0 && k < kMaxScenes) {
                Piece::Snap x;
                while (ls >> x.id >> x.v >> x.vy) p->scene[size_t(k)].push_back(x);
            }
        } else if (kw == "link" && int(r.links.size()) < kMaxLinks) {
            Link l; ls >> l.piece >> l.out >> l.lo >> l.hi;
            std::getline(ls, l.target);
            if (!l.target.empty() && l.target[0] == ' ') l.target.erase(0, 1);
            if (!l.target.empty()) r.links.push_back(l);
        }
    }
    if (!head) return false;
    for (const auto& p : r.pieces) r.nextId = std::max(r.nextId, p.id + 1);
    out = std::move(r);
    return true;
}

} // namespace evk::rig
