#include "d3_corn_writer.h"

#include "m2_corn_writer.h"

#include "d3_frame_cfx.h"
#include "d3_path_cfx.h"
#include "d3_root_cfx.h"
#include "d3_space_cfx.h"

#include "renderer/particle/d3/d3_channels.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <tuple>

namespace whiteout::flakes {

namespace {

namespace pd3 = ::whiteout::flakes::renderer::particle::d3;

template <std::size_t N>
std::string_view Text(const uint8_t (&bytes)[N]) {
    return std::string_view(reinterpret_cast<const char*>(bytes), N);
}

/// One frame at 60 fps, the period `NormalisedTime` reads as no time at all.
constexpr f32 kOneFrame = 1.0f / 60.0f;
/// The engine's live-particle ceiling.
constexpr f32 kMaxLive = 4096.0f;
/// The ring of (death, count) batches a system keeps its live count by.
constexpr u32 kRingSlots = 8;

std::string F(f32 v) {
    return CfxFloat(v);
}

std::string V3(f32 x, f32 y, f32 z) {
    return CfxVec3(x, y, z);
}

std::string Scale3(f32 k) {
    return V3(k, k, k);
}

/// One program's text: its `needs` and its statements.
struct Program {
    std::vector<std::string> needs;
    std::vector<std::string> lines;
    /// Fields already read into a local, by name.
    std::map<std::string, std::string> read;
    /// Cached time expressions, by key.
    std::map<std::string, std::string> times;

    void Need(const std::string& name, const std::string& type) {
        const std::string line = "\"" + name + "\" : " + type + ";";
        if (std::find(needs.begin(), needs.end(), line) == needs.end())
            needs.push_back(line);
    }
    void Let(const std::string& name, const std::string& type, const std::string& expr) {
        lines.push_back("let " + name + " : " + type + " = " + expr + ";");
    }
    void Store(const std::string& name, const std::string& type, const std::string& expr) {
        Need(name, type);
        lines.push_back(name + " = " + expr + ";");
    }
    void Line(const std::string& line) {
        lines.push_back(line);
    }
    /// Field @p name into a local, once: a field re-read after a store in the
    /// same program compiles wrong (M2_CORN_EMITTER_DESIGN.md §1.1).
    std::string Read(const std::string& name, const std::string& type) {
        const auto found = read.find(name);
        if (found != read.end())
            return found->second;
        Need(name, type);
        const std::string local = "l" + name;
        Let(local, type, name);
        read[name] = local;
        return local;
    }
    void Write(CfxWriter& w, const std::string& head) const {
        w.Open(head);
        if (!needs.empty()) {
            w.Open("needs");
            for (const std::string& n : needs)
                w.Line(n);
            w.Close();
        }
        for (const std::string& l : lines)
            w.Line(l);
        w.Close();
    }
};

struct Layer {
    std::vector<std::string> properties;
    std::set<std::string> attributes;
    /// (name the code reads it by, handle in samplers.cfx)
    std::vector<std::pair<std::string, std::string>> samplers;
    /// Its root payload and the events it kicks, written verbatim.
    std::string events;
    Program init;
    Program evolve;
    std::string bind;
};

bool Kills(const Program& p) {
    return std::any_of(p.lines.begin(), p.lines.end(),
                       [](const std::string& l) { return l.find("self.kill(") != std::string::npos; });
}

/// A layer that calls `self.kill` needs `metaData` and `NeedsEvolveOnDeath`,
/// or the game's kill does nothing (M2_CORN_EMITTER_DESIGN.md §17).
std::vector<std::string> Properties(const Layer& L) {
    std::vector<std::string> out = L.properties;
    if (Kills(L.init) || Kills(L.evolve))
        for (const char* p : {"NeedsEvolveOnDeath;", "metaData;"})
            if (std::find(out.begin(), out.end(), p) == out.end())
                out.push_back(p);
    return out;
}

std::vector<std::string> Lines(const std::string& text) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t end = text.find('\n', at);
        out.push_back(text.substr(at, end == std::string::npos ? std::string::npos : end - at));
        if (end == std::string::npos)
            break;
        at = end + 1;
    }
    return out;
}

void WriteLayer(CfxWriter& w, const std::string& name, const Layer& L) {
    w.Open("layer " + name);
    w.Open("properties");
    for (const std::string& p : Properties(L))
        w.Line(p);
    for (const auto& [sname, handle] : L.samplers)
        w.Line("sampler \"" + sname + "\" : Curve = &" + handle + ";");
    for (const std::string& a : L.attributes)
        w.Line("attrib \"__a_" + a + "\";");
    w.Close();
    for (const std::string& line : Lines(L.events))
        if (!line.empty())
            w.Line(line);
    L.init.Write(w, "init");
    L.evolve.Write(w, "evolve");
    for (const std::string& line : Lines(L.bind))
        if (!line.empty())
            w.Line(line);
    w.Close();
}

/// A payload layout: the fields an event carries, in element order.
struct Payload {
    std::vector<std::pair<std::string, std::string>> fields;

    u32 Add(const std::string& name, const std::string& type) {
        fields.emplace_back(name, type);
        return static_cast<u32>(fields.size() - 1);
    }
    std::string Event(const std::string& name) const {
        std::string out = "event " + name + " {\n";
        for (const auto& [n, t] : fields)
            out += "    " + n + " : " + t + " = 0;\n";
        return out + "}\n";
    }
    std::string Root() const {
        if (fields.empty())
            return "root;\n";
        std::string out = "root {\n";
        for (const auto& [n, t] : fields)
            out += "    " + n + " : " + t + " = 1;\n";
        return out + "}\n";
    }
};

/// Appends the elements of a kick in @p ev: `(name, from, to, lerp)`, the
/// payload's order. @p slot is the event's place in its layer's event list,
/// which sizes its payload cache. Returns the key to kick.
std::string AppendPayload(Program& ev, const std::string& event, u32 slot, const std::string& gen,
                          const std::string& tag,
                          const std::vector<std::tuple<std::string, std::string, int>>& elements) {
    std::string chain = "w_" + tag + "key";
    ev.Let(chain, "i32", event + ".initPayload(" + std::to_string(slot) + ", " + gen + ")");
    for (std::size_t e = 0; e < elements.size(); ++e) {
        const auto& [from, to, lerp] = elements[e];
        const std::string el = "w_" + tag + "el" + std::to_string(e);
        const std::string key = "w_" + tag + "ky" + std::to_string(e);
        ev.Let(el, "i32", "buildPayloadElement(" + gen + ", " + from + ", " + to + ", " + std::to_string(lerp) + ")");
        ev.Let(key, "i32", event + ".appendPayload(" + chain + ", " + std::to_string(e) + ", " + el + ")");
        chain = key;
    }
    return chain;
}

/// The value range a path's draw spans: does any node's start differ from its
/// end?
bool Random(const pd3::Path& p, u32 comps) {
    for (const pd3::PathNode& n : p.nodes)
        for (u32 c = 0; c < comps; ++c)
            if (n.start.data[c] != n.end.data[c])
                return true;
    return false;
}

/// The mean of a draw through distribution @p kind.
f32 MeanDraw(i32 kind) {
    constexpr u32 kSteps = 1024;
    f64 sum = 0.0;
    for (u32 i = 0; i < kSteps; ++i)
        sum += pd3::ApplyDistribution(kind, (static_cast<f32>(i) + 0.5f) / static_cast<f32>(kSteps));
    return static_cast<f32>(sum / kSteps);
}

/// A draw through the path's distribution, as CFX.
std::string DrawExpr(Program& p, const std::string& name, i32 distribution) {
    p.Let(name + "u", "f32", "rand(0.0, 1.0)");
    if (distribution <= 0 || distribution > 8)
        return name + "u";
    return "d3.dist" + std::to_string(distribution) + "(" + name + "u)";
}

/// A clock a path is read against: the particle's life, or its system's.
struct Clock {
    std::string tag;     ///< Names the cached time locals.
    std::string time;    ///< The local holding the time, seconds.
    std::string period;  ///< Its period: a local or a literal.
    bool wrapped = false; ///< Time mode 1.
    bool zero = false;    ///< The period is no time: every path reads t = 0.
    /// The period may be one frame at run time (a particle's), which reads t = 0.
    bool frameGuard = false;
    /// A stop's wind-down weight, as CFX: the clock reads the curve's end side,
    /// `loopEnd + w·(1 - loopEnd)` (time mode 2's second sample). Empty for none.
    std::string windT;
};

/// What a driver multiplies a sample by, as CFX, or empty. A viewer has the
/// inputs of modes 3 and 6 only on a particle's clock; elsewhere every mode
/// takes the branch the engine takes with no actor (`EvalDriver`). Mode 1 reads
/// the spawn's driver t, @p spawnT, or the local @p spawnTLocal where the
/// owner hands it over at run time.
std::string DriverExpr(const pd3::Driver& d, bool particleClock, f32 spawnT, const std::string& spawnTLocal) {
    switch (d.mode) {
    case 1:
        if (!spawnTLocal.empty())
            return "(" + F(d.lo) + " + " + spawnTLocal + " * " + F(d.hi - d.lo) + ")";
        return F(d.lo + spawnT * (d.hi - d.lo));
    case 4:
    case 5:
    case 8:
    case 9:
    case 12:
    case 13:
        return F(d.hi);
    case 3:
        return particleClock ? "(" + F(d.lo) + " + " + F(d.hi - d.lo) + " * w_dn)" : F(d.lo);
    case 6:
        return particleClock ? "(" + F(d.lo) + " + " + F(d.hi - d.lo) + " * w_hn)" : F(d.lo);
    default:
        return {};
    }
}

/// The writer of one effect.
class Writer {
public:
    explicit Writer(const D3CornEffect& e) : e_(e) {}

    D3CornBundleText Write() {
        WriteGate();
        for (u32 k = 0; k < e_.launches.size(); ++k)
            WriteSystem(k);

        D3CornBundleText out;
        out.files.emplace_back("effect.cfx", EffectText());
        out.files.emplace_back("functions.cfx", FunctionsText());
        out.files.emplace_back("samplers.cfx", samplers_.Text());
        out.files.emplace_back("renderers.cfx", renderers_.Text());
        out.files.emplace_back("code.cfx", CodeText());
        out.notes = notes_;
        out.generated = generated_;
        return out;
    }

private:
    const D3CornSystem& SystemOf(u32 launch) const {
        return e_.systems[e_.launches[launch].system];
    }
    std::string Lane(Layer& L) {
        L.attributes.insert("Game.EmissionRateMultiplier");
        return "Wc3.Attributes.EmissionRateMultiplier";
    }
    /// The run-time driver t @p prog reads a mode-1 driver by, or empty: a
    /// particle-owned child's, handed over by its owner (§5.6).
    std::string SpawnTLocal(Program& prog, const pd3::Driver& d) {
        if (d.mode != 1)
            return {};
        const auto found = spawnTOf_.find(&prog);
        return found == spawnTOf_.end() ? std::string() : found->second(prog);
    }
    /// The launches the Gate starts, in order: their place is their event's.
    std::vector<u32> Roots() const {
        std::vector<u32> roots;
        for (u32 k = 0; k < e_.launches.size(); ++k)
            if (e_.launches[k].parent < 0)
                roots.push_back(k);
        return roots;
    }
    /// The children launch @p k's messages start, in order.
    std::vector<u32> ChildrenOf(u32 k, bool bySystem) const {
        std::vector<u32> out;
        for (u32 j = 0; j < e_.launches.size(); ++j) {
            const D3CornLaunch& l = e_.launches[j];
            const bool system = l.message == pd3::kPrtMsgSpawned || l.message == pd3::kPrtMsgStopping;
            if (l.parent == static_cast<i32>(k) && system == bySystem)
                out.push_back(j);
        }
        return out;
    }
    /// What a launch's Sys is handed when it starts: where, the lane it starts
    /// at, and its owner's step for its driver.
    Payload StartOf(u32 k) const {
        Payload p;
        p.Add("w_so", "f32x3");
        if (e_.laned)
            p.Add("w_sl", "f32");
        if (e_.launches[k].ownerStep)
            p.Add("w_sdt", "f32");
        return p;
    }
    /// A child's event, by its message: `X` from its system, `B`/`D` from a
    /// particle's birth or death.
    std::string ChildEvent(u32 j) const {
        const i32 m = e_.launches[j].message;
        const char* tag = m == pd3::kPrtMsgParticleBorn  ? "__e_B"
                          : m == pd3::kPrtMsgParticleDied ? "__e_D"
                                                          : "__e_X";
        return tag + std::to_string(j);
    }
    void Note(const std::string& note) {
        if (std::find(notes_.begin(), notes_.end(), note) == notes_.end())
            notes_.push_back(note);
    }
    /// The AlphaRemap map @p s draws through, or empty: for its dissolve
    /// tail, or its alpha's gain and clamp, where the export writes maps.
    std::string AlphaMap(const D3CornSheet& s) const {
        if (e_.generatedFolder.empty() || (!s.erosion && s.alphaMapGain <= 1.0f))
            return {};
        return e_.generatedFolder + "/" + CornGeneratedName(D3AlphaLutFor(s.alphaMapGain));
    }

    // --- reading a path ----------------------------------------------------

    /// @p expr in a local of @p prog, once per @p key.
    static std::string Cached(Program& prog, const std::string& key, const std::string& expr) {
        const auto found = prog.times.find(key);
        if (found != prog.times.end())
            return found->second;
        const std::string name = "w_t" + std::to_string(prog.times.size()) + "_" + key.substr(0, 1);
        prog.Let(name, "f32", expr);
        prog.times[key] = name;
        return name;
    }

    /// The time @p p reads at on @p clock (`NormalisedTime`): the quotient,
    /// wrapped in time mode 1 into the path's own loop range; none at all over
    /// a period of no time or of one frame.
    std::string TimeOf(Program& prog, const Clock& clock, const pd3::Path& p) {
        if (!clock.windT.empty())
            return Cached(prog, clock.tag + "e" + F(p.loopEnd),
                          F(p.loopEnd) + " + " + clock.windT + " * " + F(1.0f - p.loopEnd));
        if (clock.zero)
            return "0.0";
        const std::string guard = "abs(" + clock.period + " - " + F(kOneFrame) + ") < 0.0000001";
        std::string q = clock.time + " / " + clock.period;
        if (clock.frameGuard)
            q = "select(" + guard + ", 0.0, " + q + ")";
        q = Cached(prog, clock.tag + "q", q);
        if (!clock.wrapped)
            return q;
        if (p.loopStart < pd3::kEpsilon && p.loopEnd > pd3::kNearlyOne)
            return Cached(prog, clock.tag + "f", "frac(" + q + ")");
        std::string wrapped = "d3.wrap_loop(" + clock.time + ", " + clock.period + ", " + F(p.loopStart) + ", " +
                              F(p.loopEnd) + ")";
        if (clock.frameGuard)
            wrapped = "select(" + guard + ", 0.0, " + wrapped + ")";
        return Cached(prog, clock.tag + "w" + F(p.loopStart) + "_" + F(p.loopEnd), wrapped);
    }

    /// A curve of @p p's nodes, @p channels wide, sampled at @p clock's time
    /// into a local of @p prog; the layer names it, samplers.cfx holds it.
    std::string CurveLocal(Layer& L, Program& prog, const std::string& handle, const pd3::Path& p,
                           const Clock& clock, u32 channels,
                           const std::function<std::vector<f32>(const pd3::PathNode&)>& at) {
        const std::string h = "w_h" + handle;
        if (curves_.insert(h).second) {
            std::vector<CfxCurveKey> keys;
            for (const pd3::PathNode& node : p.nodes)
                keys.push_back({node.time, at(node)});
            samplers_.Blank();
            for (const std::string& line : Lines(CfxCurve(h, channels, keys)))
                samplers_.Line(line);
        }
        const std::string s = "w_s" + handle;
        if (std::find_if(L.samplers.begin(), L.samplers.end(), [&](const auto& x) { return x.first == s; }) ==
            L.samplers.end())
            L.samplers.emplace_back(s, h);
        prog.Need(s, channels == 1 ? "samplerCurve1C" : "samplerCurve3C");
        const std::string local = "w_v" + handle + clock.tag;
        if (prog.read.insert({local, local}).second)
            prog.Let(local, channels == 1 ? "f32" : "f32x3", s + ".sample(" + TimeOf(prog, clock, p) + ")");
        return local;
    }

    /// Path @p p of channel @p id as CFX, read in @p prog of @p L on @p clock,
    /// its lanes lerped by @p r (empty: the path has no spread). @p comps is
    /// 1, 3, or 4 for a colour, which is read as its RGB. Empty when the path is
    /// absent.
    std::string PathValue(Layer& L, Program& prog, const std::string& handle, const pd3::Path& p, u32 comps,
                          const Clock& clock, const std::string& r, bool particleClock) {
        if (p.nodes.empty())
            return {};
        const u32 lanes = comps == 4 ? 3 : comps;
        const bool spread = !r.empty() && Random(p, lanes);
        const std::string rr = comps == 4 && spread ? r + ".xxx" : r;
        const std::string mul = DriverExpr(p.driver, particleClock, spawnT_, SpawnTLocal(prog, p.driver));
        const auto literal = [&](const Vector4f& v) {
            return lanes == 1 ? F(v.x) : V3(v.x, v.y, v.z);
        };
        std::string value;
        if (p.nodes.size() == 1) {
            const pd3::PathNode& n = p.nodes[0];
            if (!spread) {
                value = literal(n.start);
            } else {
                const Vector4f d{n.end.x - n.start.x, n.end.y - n.start.y, n.end.z - n.start.z, 0.0f};
                value = "(" + literal(n.start) + " + " + literal(d) + " * " + rr + ")";
            }
        } else if (lanes == 1) {
            // A scalar: one curve, its two lanes side by side.
            if (spread) {
                const std::string v = CurveLocal(L, prog, handle, p, clock, 3, [](const pd3::PathNode& n) {
                    return std::vector<f32>{n.start.x, n.end.x, 0.0f};
                });
                value = "(" + v + ".x + (" + v + ".y - " + v + ".x) * " + rr + ")";
            } else {
                value = CurveLocal(L, prog, handle + "s1", p, clock, 1,
                                   [](const pd3::PathNode& n) { return std::vector<f32>{n.start.x}; });
            }
        } else {
            // A vector or a colour: a curve per lane.
            const std::string s = CurveLocal(L, prog, handle + "s", p, clock, 3, [](const pd3::PathNode& n) {
                return std::vector<f32>{n.start.x, n.start.y, n.start.z};
            });
            if (spread) {
                const std::string e = CurveLocal(L, prog, handle + "e", p, clock, 3, [](const pd3::PathNode& n) {
                    return std::vector<f32>{n.end.x, n.end.y, n.end.z};
                });
                value = "(" + s + " + (" + e + " - " + s + ") * " + rr + ")";
            } else {
                value = s;
            }
        }
        if (!mul.empty())
            value = lanes == 1 ? "(" + value + " * " + mul + ")" : "(" + value + " * (" + mul + ").xxx)";
        return value;
    }

    /// The two lanes of scalar path @p p at its clock's time, with no draw
    /// (`ScalarEndpoints`): `lo` and `hi` as CFX.
    std::pair<std::string, std::string> Endpoints(Layer& L, Program& prog, const std::string& handle,
                                                  const pd3::Path& p, const Clock& clock) {
        if (p.nodes.empty())
            return {"0.0", "0.0"};
        const std::string mul = DriverExpr(p.driver, false, spawnT_, SpawnTLocal(prog, p.driver));
        const auto scaled = [&](const std::string& v) { return mul.empty() ? v : "(" + v + " * " + mul + ")"; };
        if (p.nodes.size() == 1)
            return {scaled(F(p.nodes[0].start.x)), scaled(F(p.nodes[0].end.x))};
        const std::string v = CurveLocal(L, prog, handle, p, clock, 3, [](const pd3::PathNode& n) {
            return std::vector<f32>{n.start.x, n.end.x, 0.0f};
        });
        return {scaled(v + ".x"), scaled(v + ".y")};
    }

    /// A vector path at its lanes' two ends (`SampleAt` at r = 0 and r = 1),
    /// for the box.
    std::pair<std::string, std::string> VectorEnds(Layer& L, Program& prog, const std::string& handle,
                                                   const pd3::Path& p, const Clock& clock) {
        if (p.nodes.empty())
            return {V3(0, 0, 0), V3(0, 0, 0)};
        if (p.nodes.size() == 1) {
            const pd3::PathNode& n = p.nodes[0];
            return {V3(n.start.x, n.start.y, n.start.z), V3(n.end.x, n.end.y, n.end.z)};
        }
        const std::string lo = CurveLocal(L, prog, handle + "s", p, clock, 3, [](const pd3::PathNode& n) {
            return std::vector<f32>{n.start.x, n.start.y, n.start.z};
        });
        const std::string hi = CurveLocal(L, prog, handle + "e", p, clock, 3, [](const pd3::PathNode& n) {
            return std::vector<f32>{n.end.x, n.end.y, n.end.z};
        });
        return {lo, hi};
    }

    // --- the Gate -----------------------------------------------------------

    /// Where each launch's member sits in its choice's draw: `[lo, hi)` of the
    /// unit interval, by weight. Launches outside a choice take all of it.
    std::vector<std::pair<f32, f32>> ChoiceBounds() const {
        std::vector<std::pair<f32, f32>> out(e_.launches.size(), {-1.0f, 2.0f});
        std::map<i32, std::vector<std::pair<i32, i32>>> members; // choice -> (member, weight)
        for (const D3CornLaunch& l : e_.launches) {
            if (l.choice < 0)
                continue;
            auto& list = members[l.choice];
            if (std::none_of(list.begin(), list.end(), [&](const auto& m) { return m.first == l.member; }))
                list.emplace_back(l.member, std::max(0, l.weight));
        }
        for (u32 k = 0; k < e_.launches.size(); ++k) {
            const D3CornLaunch& l = e_.launches[k];
            if (l.choice < 0)
                continue;
            const auto& list = members[l.choice];
            f32 total = 0.0f;
            for (const auto& m : list)
                total += static_cast<f32>(m.second);
            f32 at = 0.0f;
            for (std::size_t i = 0; i < list.size(); ++i) {
                const f32 share = total > 0.0f ? static_cast<f32>(list[i].second) / total : (i == 0 ? 1.0f : 0.0f);
                if (list[i].first == l.member) {
                    out[k] = {i == 0 ? -1.0f : at, i + 1 == list.size() ? 2.0f : at + share};
                    break;
                }
                at += share;
            }
        }
        return out;
    }

    /// Whether launch @p k plays this fire, as CFX: its chance won, and its
    /// choice's draw (`w_cq<choice>`) landed on its member.
    std::string Plays(Program& p, u32 k, const std::pair<f32, f32>& bounds) {
        const D3CornLaunch& l = e_.launches[k];
        const std::string n = std::to_string(k);
        std::string plays = "true";
        if (l.chance < 0.999f) {
            p.Let("w_gr" + n, "f32", "rand(0.0, 1.0)");
            plays = "(w_gr" + n + " < " + F(l.chance) + ")";
        }
        if (l.choice >= 0) {
            const std::string u = "w_cq" + std::to_string(l.choice);
            const std::string in = "((" + u + " >= " + F(bounds.first) + ") & (" + u + " < " + F(bounds.second) + "))";
            plays = plays == "true" ? in : "(" + plays + " & " + in + ")";
        }
        return plays;
    }

    /// Launch @p k's delay this fire, as CFX: its minimum and a draw in its spread.
    std::string DelayOf(Program& p, u32 k) {
        const D3CornLaunch& l = e_.launches[k];
        if (l.delaySpread <= 0.0f)
            return F(l.delay);
        const std::string n = std::to_string(k);
        p.Let("w_gs" + n, "f32", "rand(0.0, 1.0)");
        return "(" + F(l.delay) + " + w_gs" + n + " * " + F(l.delaySpread) + ")";
    }

    /// One draw per choice, for the fire this program makes.
    void DrawChoices(Program& p) {
        std::set<i32> drawn;
        for (const D3CornLaunch& l : e_.launches)
            if (l.choice >= 0 && drawn.insert(l.choice).second)
                p.Let("w_cq" + std::to_string(l.choice), "f32", "rand(0.0, 1.0)");
    }

    void WriteGate() {
        Layer& G = gate_;
        G.properties = {"Events = [];"};
        Program& in = G.init;
        Program& ev = G.evolve;
        const std::vector<std::pair<f32, f32>> bounds = ChoiceBounds();
        const std::vector<u32> roots = Roots();
        in.Line("self.invLife = 0.0;");
        in.Store("w_ga", "f32", "0.0");
        if (e_.laned)
            in.Store("w_gp", "f32", "0.0");
        else
            DrawChoices(in);
        for (const u32 k : roots) {
            const std::string n = std::to_string(k);
            // Once, after the delay, if the fire's rolls say so; on a lane,
            // when the lane fires.
            if (e_.laned) {
                in.Store("w_gd" + n, "f32", "-1.0");
            } else {
                const std::string plays = Plays(in, k, bounds[k]);
                const std::string delay = DelayOf(in, k);
                in.Store("w_gd" + n, "f32", plays == "true" ? delay : "select(" + plays + ", " + delay + ", -1.0)");
            }
            in.Store("w_gc" + n, "i32x2", "#i32x2(0, 0)");
        }

        ev.Let("w_running", "bool", "effect.isRunning()");
        ev.Line("self.kill(lnot(w_running));");
        ev.Let("w_dt", "f32", "scene.dt");
        const std::string age = ev.Read("w_ga", "f32");
        ev.Let("w_a1", "f32", age + " + w_dt");
        if (e_.laned) {
            // The lane rises through 1 at the event, or falls back while above
            // it when the clip wraps; -1 is another clip.
            ev.Let("w_lv", "f32", Lane(G));
            const std::string prev = ev.Read("w_gp", "f32");
            ev.Let("w_fire", "bool", "(w_lv >= 1.0) & ((" + prev + " < 1.0) | (w_lv < " + prev + " - 0.0001))");
            // A stop's band, or another clip: a spawn still waiting on its
            // delay never happens.
            ev.Let("w_cancel", "bool", "(w_lv < -0.5) | ((w_lv > 0.25) & (w_lv < 0.75))");
        }
        ev.Let("w_org", "f32x3", "d3.origin_now()");
        if (e_.laned)
            DrawChoices(ev);
        for (u32 slot = 0; slot < roots.size(); ++slot) {
            const u32 k = roots[slot];
            const std::string n = std::to_string(k);
            const std::string due = ev.Read("w_gd" + n, "f32");
            std::string dd = due;
            if (e_.laned) {
                dd = "w_dd" + n;
                const std::string plays = Plays(ev, k, bounds[k]);
                const std::string fires = plays == "true" ? std::string("w_fire") : "(w_fire & " + plays + ")";
                ev.Let(dd, "f32", "select(" + fires + ", w_a1 + " + DelayOf(ev, k) + ", select(w_cancel, -1.0, " + due +
                                      "))");
            }
            ev.Let("w_go" + n, "bool", "(" + dd + " >= 0.0) & (w_a1 >= " + dd + ")");
            const std::string acc = ev.Read("w_gc" + n, "i32x2");
            ev.Let("w_gg" + n, "i32x3", "generate(" + acc + ", select(w_go" + n + ", 1.0, 0.0), 1.0, 0.0, 1.0)");
            std::vector<std::tuple<std::string, std::string, int>> elements = {{"w_org", "w_org", 0}};
            if (e_.laned)
                elements.emplace_back("w_lv", "w_lv", 0);
            const std::string key = AppendPayload(ev, "__e_S" + n, slot, "w_gg" + n, "g" + n, elements);
            ev.Line("__e_S" + n + ".kick(" + key + ");");
            ev.Store("w_gc" + n, "i32x2", "w_gg" + n + ".xy");
            ev.Store("w_gd" + n, "f32", "select(w_go" + n + ", -1.0, " + dd + ")");
        }
        ev.Store("w_ga", "f32", "w_a1");
        if (e_.laned)
            ev.Store("w_gp", "f32", "w_lv");

        std::string events = "root;\n";
        for (const u32 k : roots)
            events += StartOf(k).Event("__e_S" + std::to_string(k));
        G.events = events;
    }

    // --- one system ----------------------------------------------------------

    void WriteSystem(u32 k) {
        const D3CornSystem& system = SystemOf(k);
        const pd3::EmitterDesc& d = *system.desc;
        const D3CornSheet& sheet = system.sheet;
        const bool detached = e_.launches[k].detached;
        const std::string n = std::to_string(k);
        const f32 sim = e_.simScale;
        spawnT_ = e_.launches[k].driverT;

        // What the system is, once.
        const bool persistent = d.Has(pd3::PrtFlag::Persistent);
        // An actor particle is a model the system places, still where it was
        // born, and lives until the system releases (`Emitter::Release`); its
        // lifetime only times its curves.
        const bool actors = !system.actorModel.empty();
        const bool unwrapped = d.Has(pd3::PrtFlag::ParticleUnwrapped);
        const bool mortal = unwrapped && !actors;
        f32 lifeScale = 1.0f;
        if (d.lifetimeRandom.mode == 10)
            lifeScale = 0.5f * (d.lifetimeRandom.lo + d.lifetimeRandom.hi);
        const f32 sysLife = d.lifetime * lifeScale;
        const bool releases = !persistent && sysLife > 0.0f;
        // Bit 8 carries the live particles with the emitter; bit 29 by its
        // translation alone. A detached system's emitter stays put.
        const bool carried = !detached && d.Has(pd3::PrtFlag::BirthAtEmitter);
        const bool carriedTurns = carried && !d.Has(pd3::PrtFlag::CarryWithoutRotation);
        const bool solver = d.systemType == pd3::SystemType::Swarm || d.systemType == pd3::SystemType::RibbonPhysics;

        if (d.preSimulate > 0.0f)
            Note("its pre-simulation is not run: the system starts empty");
        if (d.SamplesModelSurface())
            Note(e_.launches[k].surface
                     ? "it emits from the model's surface in Diablo III, here from the box each bone it is skinned "
                       "to fills"
                     : "it emits from the model's surface in Diablo III, here from the hardpoint");
        if (d.Has(pd3::PrtFlag::PlaceOnGround) || d.Has(pd3::PrtFlag::FollowGround))
            Note("its ground placement is not written");
        if (d.Cap(pd3::kCapSeek))
            Note("its seek has no target, as in the viewer");
        if (solver)
            Note("it holds where it is born (no solver), as in the viewer");
        if (!mortal && d.Has(pd3::kChTargetCount) &&
            (d.Has(pd3::PrtFlag::KillRadius) || d.Has(pd3::PrtFlag::FlipbookRetires)))
            Note("its target count does not replace a particle the kill radius or the flip-book's end takes");
        for (const std::string& note : sheet.notes)
            Note(note);
        // A stop (`RequestStop`), the lap's re-fire's or a graceful one, winds
        // a persistent system down over its emission period and then releases
        // it, its particles with it; any other system runs on.
        const bool windsDown = e_.laned && persistent && d.emissionPeriod > 0.0f;
        const std::vector<u32> systemChildren = ChildrenOf(k, true);
        const std::vector<u32> particleChildren = ChildrenOf(k, false);
        const bool watchesStop =
            e_.laned && (persistent || std::any_of(systemChildren.begin(), systemChildren.end(), [&](u32 j) {
                             return e_.launches[j].message == pd3::kPrtMsgStopping;
                         }));
        const bool ownerStep = e_.launches[k].ownerStep;

        // The emitter clock: the system's age over its lifetime, wrapped when
        // it is persistent.
        const auto emitterClock = [&](const std::string& tag, const std::string& time) {
            Clock c;
            c.tag = tag;
            c.time = time;
            c.period = F(sysLife);
            c.wrapped = persistent;
            c.zero = sysLife <= 0.0f || sysLife == kOneFrame;
            return c;
        };

        // ---- System -----------------------------------------------------
        Layer& S = sys_.emplace_back();
        S.properties = {"Events = [];"};
        S.events = StartOf(k).Root();
        Program& sin = S.init;
        Program& sev = S.evolve;
        spawnTOf_.clear();
        sin.Line("self.invLife = 0.0;");
        sin.Let("w_o", "f32x3", "extractPayloadElementF3(0)");
        sin.Store("w_sorg", "f32x3", "w_o");
        sin.Store("w_sprev", "f32x3", "w_o");
        sin.Store("w_sage", "f32", "0.0");
        sin.Store("w_sacc", "i32x2", "#i32x2(0, 0)");
        u32 startElement = 1;
        if (e_.laned) {
            sin.Let("w_l", "f32", "extractPayloadElementF1(" + std::to_string(startElement++) + ")");
            sin.Store("w_slv", "f32", "w_l");
        }
        if (ownerStep) {
            // The owner's step, which a mode-1 driver reads as its t (§5.6).
            sin.Let("w_sdt0", "f32", "extractPayloadElementF1(" + std::to_string(startElement++) + ")");
            sin.Store("w_sdt", "f32", "w_sdt0");
            spawnTOf_[&sin] = [](Program&) { return std::string("w_sdt0"); };
            spawnTOf_[&sev] = [](Program& p) { return p.Read("w_sdt", "f32"); };
        }
        if (windsDown)
            sin.Store("w_sws", "f32", "-1.0");
        for (const u32 j : systemChildren) {
            // Each fires once: its delay after the start, or after the stop.
            sin.Store("w_xk" + std::to_string(j), "f32", "0.0");
            sin.Store("w_xc" + std::to_string(j), "i32x2", "#i32x2(0, 0)");
            if (e_.launches[j].message == pd3::kPrtMsgStopping)
                sin.Store("w_xs" + std::to_string(j), "f32", "-1.0");
        }
        // The emitter's own draws, one per channel (`sys+28`).
        const auto emitterDraw = [&](i32 id) -> std::string {
            const pd3::Path& p = d.Channel(id);
            if (p.nodes.empty() || !Random(p, p.components == 3 ? 3 : 1))
                return {};
            const std::string field = "w_se" + std::to_string(id);
            if (emitterDraws_.insert({k, id}).second)
                sin.Store(field, "f32", DrawExpr(sin, "w_d" + std::to_string(id), p.distribution));
            return field;
        };
        if (mortal) {
            sin.Store("w_srd0", "f32x4", "#f32x4(-1.0, -1.0, -1.0, -1.0)");
            sin.Store("w_srd1", "f32x4", "#f32x4(-1.0, -1.0, -1.0, -1.0)");
            sin.Store("w_src0", "f32x4", "#f32x4(0.0, 0.0, 0.0, 0.0)");
            sin.Store("w_src1", "f32x4", "#f32x4(0.0, 0.0, 0.0, 0.0)");
        } else {
            sin.Store("w_scnt", "f32", "0.0");
        }

        sev.Let("w_running", "bool", "effect.isRunning()");
        sev.Line("self.kill(lnot(w_running));");
        sev.Let("w_dt", "f32", "scene.dt");
        sev.Let("w_a1", "f32", sev.Read("w_sage", "f32") + " + w_dt");
        if (releases)
            sev.Line("self.kill(w_a1 >= " + F(sysLife) + ");");
        if (e_.laned) {
            // -1 is another clip or a stop at once: released. Below the value
            // it started at is a stop: the clip wrapped into its next lap, or a
            // graceful stop's band.
            sev.Let("w_lv", "f32", Lane(S));
            sev.Line("self.kill(w_lv < -0.5);");
            if (watchesStop)
                sev.Let("w_stop", "bool", "w_lv < " + sev.Read("w_slv", "f32") + " - 0.0001");
            if (windsDown) {
                const std::string ws = sev.Read("w_sws", "f32");
                sev.Let("w_ws1", "f32", "select((" + ws + " < 0.0) & w_stop, w_a1, " + ws + ")");
                sev.Store("w_sws", "f32", "w_ws1");
                sev.Let("w_wd", "f32", "select(w_ws1 >= 0.0, clamp((w_a1 - w_ws1) / " + F(d.emissionPeriod) +
                                           ", 0.0, 1.0), 0.0)");
                sev.Line("self.kill((w_ws1 >= 0.0) & (w_a1 - w_ws1 >= " + F(d.emissionPeriod) + "));");
            } else if (persistent) {
                sev.Line("self.kill(w_stop);");
            }
        }
        const Clock sclk = emitterClock("s", "w_a1");
        // The wind-down's second sample, toward each curve's end.
        Clock wclk = sclk;
        wclk.tag = "w";
        wclk.windT = "w_wd";
        const std::string now = detached ? sev.Read("w_sorg", "f32x3") : std::string("w_now");
        if (!detached)
            sev.Let("w_now", "f32x3", "d3.origin_now()");
        const std::string last = sev.Read("w_sprev", "f32x3");

        // The three drivers of the accumulator (`TickEmit`).
        const auto emitterValue = [&](i32 id, Program& prog, const Clock& clk, const std::string& r) {
            return PathValue(S, prog, n + "_" + std::to_string(id), d.Channel(id), d.Channel(id).components == 3 ? 3 : 1,
                             clk, r, false);
        };
        const auto emitterRead = [&](i32 id) {
            const std::string field = emitterDraw(id);
            return field.empty() ? field : sev.Read(field, "f32");
        };
        // An emission driver now, pulled toward its curve's end by a wind-down.
        const auto emitterNow = [&](i32 id) -> std::string {
            const std::string r = emitterRead(id);
            const std::string v = emitterValue(id, sev, sclk, r);
            if (v.empty() || !windsDown)
                return v;
            const std::string v2 = emitterValue(id, sev, wclk, r);
            return v2 == v ? v : "(" + v + " + w_wd * (" + v2 + " - " + v + "))";
        };
        const std::string rate = emitterNow(pd3::kChEmissionRate);
        // A surface's bone takes its share of the emission (§5.7).
        const f32 share = e_.launches[k].share;
        const std::string shared = share < 1.0f ? " * " + F(share) : std::string();
        sev.Let("w_amt0", "f32", rate.empty() ? std::string("0.0") : "max(" + rate + " * 60.0, 0.0) * w_dt" + shared);
        std::string amount = "w_amt0";
        if (d.Has(pd3::kChDistanceRate)) {
            // `speed · (rate·dt) · dt`, the engine's dimensions, in `.prt` units.
            const std::string per = emitterNow(pd3::kChDistanceRate);
            sev.Let("w_mv", "f32x3", now + " - " + last);
            sev.Let("w_spd", "f32", "sqrt(dot(w_mv, w_mv)) / " + F(sim) + " / max(w_dt, 0.000001)");
            const std::string clamp = d.Has(pd3::PrtFlag::ClampDistanceEmission) ? " & (w_spd < 300.0)" : "";
            sev.Let("w_per", "f32", per + " * 60.0" + shared);
            sev.Let("w_amt1", "f32", "w_amt0 + select((w_spd > 0.000001) & (w_per > 0.000001)" + clamp +
                                         ", w_spd * w_per * w_dt * w_dt, 0.0)");
            amount = "w_amt1";
        }
        const std::string acc = sev.Read("w_sacc", "i32x2");
        sev.Let("w_g0", "i32x3", "generate(" + acc + ", " + amount + ", 1.0, 0.0, 1.0)");
        sev.Let("w_c", "f32", "(w_g0.y - " + acc + ".y) as f32");
        // The target population, one by default (`sys+408 + sys+376`).
        const std::string target = emitterNow(pd3::kChTargetCount);
        if (e_.launches[k].surface) {
            // Its slice of the population, so the bones' sum is the whole.
            const std::string t = target.empty() ? std::string("1.0") : target;
            const f32 from = e_.launches[k].shareFrom;
            sev.Let("w_tgt", "f32", "floor(" + t + " * " + F(from + share) + " + 0.5) - floor(" + t + " * " + F(from) +
                                        " + 0.5)");
        } else {
            sev.Let("w_tgt", "f32", target.empty() ? std::string("1.0") : "floor(" + target + " + 0.5)");
        }
        if (mortal) {
            WriteRingAlive(sev);
        } else {
            sev.Let("w_alive", "f32", sev.Read("w_scnt", "f32"));
        }
        sev.Let("w_want", "f32", "max(min(max(w_c, w_tgt - w_alive), " + F(kMaxLive) + " - w_alive), 0.0)");
        sev.Let("w_g", "i32x3", "generate(" + acc + ", " + amount + " + (w_want - w_c), 1.0, 0.0, 1.0)");
        sev.Let("w_got", "f32", "(w_g.y - " + acc + ".y) as f32");
        if (mortal) {
            // The batch dies at ch29's MEAN lifetime; the particles draw their own.
            const pd3::Path& life = d.Channel(pd3::kChParticleLife);
            std::string mean = F(kOneFrame);
            if (!life.nodes.empty()) {
                const std::string frames = PathValue(S, sev, n + "_29m", life, 1, sclk, F(MeanDraw(life.distribution)), false);
                mean = "max(floor(" + frames + " + 0.5), 1.0) / 60.0";
            }
            sev.Let("w_death", "f32", "w_a1 + " + mean);
            WriteRingInsert(sev);
        } else {
            sev.Store("w_scnt", "f32", sev.Read("w_scnt", "f32") + " + w_got");
        }

        // What each newborn is handed (`Payload`).
        Payload birth;
        std::vector<std::tuple<std::string, std::string, int>> elements;
        birth.Add("w_po", "f32x3");
        if (d.Has(pd3::PrtFlag::BirthAtEmitter) || detached)
            elements.emplace_back(now, now, 0);
        else
            elements.emplace_back(last, now, 1);
        birth.Add("w_psa", "f32");
        elements.emplace_back("w_a1", "w_a1", 0);
        const bool needsOrigin = detached;
        if (needsOrigin) {
            birth.Add("w_pso", "f32x3");
            elements.emplace_back(now, now, 0);
        }
        if (d.shape == pd3::Shape::Ring) {
            // The spokes: the engine spreads a tick's batch evenly from one
            // random phase; the newborns read their place in the batch.
            sev.Let("w_ru", "f32", "rand(0.0, 1.0)");
            sev.Let("w_rph", "f32", "w_ru * 6.2831855");
            birth.Add("w_spk", "f32");
            elements.emplace_back("0.0", "1.0", 1);
            birth.Add("w_sph", "f32");
            elements.emplace_back("w_rph", "w_rph", 0);
        }
        for (const i32 id : {pd3::kChSizeScale, pd3::kChEffectScale}) {
            const std::string r = emitterDraw(id);
            if (r.empty())
                continue;
            const std::string local = sev.Read(r, "f32");
            birth.Add("w_pe" + std::to_string(id), "f32");
            elements.emplace_back(local, local, 0);
        }
        // A persistent system's release takes its particles, so they watch for
        // its stop: the lane it started at, and the time left of a wind-down
        // already running (else far off).
        if (e_.laned && persistent) {
            birth.Add("w_plv", "f32");
            const std::string lv = sev.Read("w_slv", "f32");
            elements.emplace_back(lv, lv, 0);
        }
        if (windsDown) {
            sev.Let("w_left", "f32", "select(w_ws1 >= 0.0, " + F(d.emissionPeriod) + " - (w_a1 - w_ws1), 1000000000.0)");
            birth.Add("w_prl", "f32");
            elements.emplace_back("w_left", "w_left", 0);
        }
        // Ch 30 shortens a newborn's life by how far the emitter moved this
        // frame (`Particle_InitLifeAndSize`); init reads no dt of its own.
        const bool lifeCut = d.Has(pd3::kChSpeedLifeCut) && !d.Channel(pd3::kChSpeedLifeCut).IsInert(0.0f);
        if (lifeCut) {
            sev.Let("w_mv30", "f32x3", now + " - " + last);
            sev.Let("w_mvd", "f32", "sqrt(dot(w_mv30, w_mv30)) / " + F(sim));
            birth.Add("w_pmv", "f32");
            elements.emplace_back("w_mvd", "w_mvd", 0);
        }
        if (ownerStep) {
            const std::string t = sev.Read("w_sdt", "f32");
            birth.Add("w_pdt", "f32");
            elements.emplace_back(t, t, 0);
        }
        const std::string key = AppendPayload(sev, "__e_P" + n, 0, "w_g", "p", elements);
        sev.Line("__e_P" + n + ".kick(" + key + ");");
        sev.Store("w_sacc", "i32x2", "w_g.xy");

        // The systems its own messages start (§5.6): 3000 once its age passes
        // the delay, 3002 the delay after its stop.
        for (u32 c = 0; c < systemChildren.size(); ++c) {
            const u32 j = systemChildren[c];
            const std::string m = std::to_string(j);
            const std::string fired = sev.Read("w_xk" + m, "f32");
            const std::string due = F(e_.launches[j].delay);
            if (e_.launches[j].message == pd3::kPrtMsgStopping) {
                const std::string at = sev.Read("w_xs" + m, "f32");
                sev.Let("w_xt" + m, "f32", "select((" + at + " < 0.0) & w_stop, w_a1, " + at + ")");
                sev.Store("w_xs" + m, "f32", "w_xt" + m);
                sev.Let("w_xgo" + m, "bool",
                        "(" + fired + " < 0.5) & (w_xt" + m + " >= 0.0) & (w_a1 - w_xt" + m + " >= " + due + ")");
            } else {
                sev.Let("w_xgo" + m, "bool", "(" + fired + " < 0.5) & (w_a1 >= " + due + ")");
            }
            const std::string acc = sev.Read("w_xc" + m, "i32x2");
            sev.Let("w_xg" + m, "i32x3", "generate(" + acc + ", select(w_xgo" + m + ", 1.0, 0.0), 1.0, 0.0, 1.0)");
            std::vector<std::tuple<std::string, std::string, int>> sent = {{now, now, 0}};
            if (e_.laned)
                sent.emplace_back("w_lv", "w_lv", 0);
            const std::string ck = AppendPayload(sev, ChildEvent(j), 1 + c, "w_xg" + m, "x" + m, sent);
            sev.Line(ChildEvent(j) + ".kick(" + ck + ");");
            sev.Store("w_xc" + m, "i32x2", "w_xg" + m + ".xy");
            sev.Store("w_xk" + m, "f32", "select(w_xgo" + m + ", 1.0, " + fired + ")");
        }
        sev.Store("w_sprev", "f32x3", now);
        sev.Store("w_sage", "f32", "w_a1");
        S.events += birth.Event("__e_P" + n);
        for (const u32 j : systemChildren)
            S.events += StartOf(j).Event(ChildEvent(j));

        // ---- Particles --------------------------------------------------
        Layer& P = part_.emplace_back();
        P.events = birth.Root();
        Program& in = P.init;
        Program& ev = P.evolve;
        const auto particleDraw = [&](i32 id) -> std::string {
            const pd3::Path& p = d.Channel(id);
            const u32 comps = p.components == 3 ? 3 : 1;
            if (p.nodes.empty() || !Random(p, comps == 3 ? 3 : (p.components == 4 ? 3 : 1)))
                return {};
            const std::string field = "w_r" + std::to_string(id);
            if (particleDraws_.insert({k, id}).second) {
                if (comps == 3) {
                    const std::string a = DrawExpr(in, "w_x" + std::to_string(id), p.distribution);
                    const std::string b = DrawExpr(in, "w_y" + std::to_string(id), p.distribution);
                    const std::string c = DrawExpr(in, "w_z" + std::to_string(id), p.distribution);
                    in.Store(field, "f32x3", "#f32x3(" + a + ", " + b + ", " + c + ")");
                } else {
                    in.Store(field, "f32", DrawExpr(in, "w_x" + std::to_string(id), p.distribution));
                }
            }
            return field;
        };
        const auto particleType = [&](i32 id) { return d.Channel(id).components == 3 ? "f32x3" : "f32"; };

        in.Let("w_o", "f32x3", "extractPayloadElementF3(0)");
        in.Let("w_sa", "f32", "extractPayloadElementF1(1)");
        u32 element = 2;
        in.Store("w_qsa", "f32", "w_sa");
        if (needsOrigin) {
            in.Let("w_so", "f32x3", "extractPayloadElementF3(" + std::to_string(element++) + ")");
            in.Store("w_qso", "f32x3", "w_so");
        }
        std::string spoke;
        std::string spokePhase;
        if (d.shape == pd3::Shape::Ring) {
            in.Let("w_pk0", "f32", "extractPayloadElementF1(" + std::to_string(element++) + ")");
            in.Let("w_pph0", "f32", "extractPayloadElementF1(" + std::to_string(element++) + ")");
            spoke = "w_pk0";
            spokePhase = "w_pph0";
        }
        std::map<i32, std::string> systemDraws;
        for (const i32 id : {pd3::kChSizeScale, pd3::kChEffectScale}) {
            const pd3::Path& p = d.Channel(id);
            if (p.nodes.empty() || !Random(p, 1))
                continue;
            const std::string local = "w_pe" + std::to_string(id) + "i";
            in.Let(local, "f32", "extractPayloadElementF1(" + std::to_string(element++) + ")");
            in.Store("w_qe" + std::to_string(id), "f32", local);
            systemDraws[id] = "w_qe" + std::to_string(id);
        }
        if (e_.laned && persistent) {
            in.Let("w_plv0", "f32", "extractPayloadElementF1(" + std::to_string(element++) + ")");
            in.Store("w_qlv", "f32", "w_plv0");
        }
        if (windsDown) {
            in.Let("w_prl0", "f32", "extractPayloadElementF1(" + std::to_string(element++) + ")");
            in.Store("w_qrl", "f32", "w_prl0");
        }
        if (lifeCut)
            in.Let("w_pmv0", "f32", "extractPayloadElementF1(" + std::to_string(element++) + ")");
        if (ownerStep) {
            in.Let("w_pdt0", "f32", "extractPayloadElementF1(" + std::to_string(element++) + ")");
            in.Store("w_qdt", "f32", "w_pdt0");
            spawnTOf_[&in] = [](Program&) { return std::string("w_pdt0"); };
            spawnTOf_[&ev] = [](Program& p) { return p.Read("w_qdt", "f32"); };
        }

        // Birth: the emitter's time, then life and size off the particle's own
        // draws (`Particle_InitLifeAndSize`).
        const Clock bclk = emitterClock("b", "w_sa");
        const pd3::Path& lifePath = d.Channel(pd3::kChParticleLife);
        std::string life = F(kOneFrame);
        if (!lifePath.nodes.empty()) {
            const std::string r29 = Random(lifePath, 1) ? DrawExpr(in, "w_l29", lifePath.distribution) : std::string();
            if (!r29.empty())
                in.Let("w_l29r", "f32", r29);
            const std::string frames = PathValue(P, in, n + "_29", lifePath, 1, bclk, r29.empty() ? "" : "w_l29r", false);
            life = "max(floor(" + frames + " + 0.5), 1.0) / 60.0";
        }
        if (lifeCut) {
            const pd3::Path& cutPath = d.Channel(pd3::kChSpeedLifeCut);
            const std::string r30 = Random(cutPath, 1) ? DrawExpr(in, "w_c30", cutPath.distribution) : std::string();
            if (!r30.empty())
                in.Let("w_c30r", "f32", r30);
            in.Let("w_life0", "f32", life);
            in.Let("w_cut", "f32", PathValue(P, in, n + "_30", cutPath, 1, bclk, r30.empty() ? "" : "w_c30r", false));
            life = "select(w_cut > 0.000001, max(min(w_life0 * (1.0 - w_cut * w_pmv0), w_life0), " + F(kOneFrame) +
                   "), w_life0)";
        }
        in.Let("w_life", "f32", life);
        in.Store("w_qlife", "f32", "w_life");
        const pd3::Path& basePath = d.Channel(pd3::kChBirthSize);
        std::string base = "1.0";
        if (!basePath.nodes.empty()) {
            const std::string r28 = Random(basePath, 1) ? DrawExpr(in, "w_b28", basePath.distribution) : std::string();
            if (!r28.empty())
                in.Let("w_b28r", "f32", r28);
            base = PathValue(P, in, n + "_28", basePath, 1, bclk, r28.empty() ? "" : "w_b28r", false);
        }
        in.Store("w_qbase", "f32", base);

        // The shape, in `.prt` units and the world's axes, about the base.
        std::string local;
        if (e_.launches[k].surface) {
            // A point of its bone's box, in the node's frame and the export's
            // units, turned into the world and taken to `.prt` units (§5.7).
            const Vector3f& lo = e_.launches[k].surfaceLo;
            const Vector3f& hi = e_.launches[k].surfaceHi;
            in.Let("w_sb", "f32x3", "#f32x3(d3.span(" + F(lo.x) + ", " + F(hi.x) + "), d3.span(" + F(lo.y) + ", " +
                                        F(hi.y) + "), d3.span(" + F(lo.z) + ", " + F(hi.z) + "))");
            in.Let("w_sl", "f32x3", "d3.emitter_dir(w_sb) * " + Scale3(0.01f / sim));
            local = "w_sl";
        } else {
            local = WriteShape(P, in, d, bclk, n, spoke, spokePhase);
        }
        const std::string origin = d.systemType == pd3::SystemType::WorldAnchored ? V3(0, 0, 0) : "w_o";
        in.Let("w_born", "f32x3", local.empty() ? origin : origin + " + " + local + " * " + Scale3(sim));
        if (carriedTurns) {
            in.Let("w_on", "f32x3", "d3.origin_now()");
            in.Store("w_qpos", "f32x3", "d3.to_emitter_now(w_born - w_on)");
        } else if (carried) {
            in.Let("w_on", "f32x3", "d3.origin_now()");
            in.Store("w_qpos", "f32x3", "w_born - w_on");
        } else {
            in.Store("w_qpos", "f32x3", "w_born");
        }
        in.Store("w_qage", "f32", "0.0");

        // The frame a quad falls back to, and the emitter frame some modes
        // read: the emitter's at birth, or the identity in mode 1.
        const pd3::PrtRenderMode mode = d.renderMode;
        const bool spin = d.Cap(pd3::kCapSpin);
        const bool camera = !spin && (mode == pd3::PrtRenderMode::CameraGated ||
                                      mode == pd3::PrtRenderMode::UnorientedAlt ||
                                      mode == pd3::PrtRenderMode::GroundAlt);
        const bool usesAxis = mode == pd3::PrtRenderMode::AxisStreak || mode == pd3::PrtRenderMode::AcrossAxis ||
                              mode == pd3::PrtRenderMode::AxisUpright || mode == pd3::PrtRenderMode::AcrossSystemXY ||
                              mode == pd3::PrtRenderMode::AcrossSystem || mode == pd3::PrtRenderMode::AcrossCameraXY ||
                              mode == pd3::PrtRenderMode::SystemStreak;
        const bool emitterFrame = mode == pd3::PrtRenderMode::EmitterFrame || mode == pd3::PrtRenderMode::Ground;
        const bool seat = !camera && !spin && mode != pd3::PrtRenderMode::Unoriented && mode != pd3::PrtRenderMode::Vertical;
        if (seat || emitterFrame || actors || (d.Cap(pd3::kCapTripleB) && !carried)) {
            in.Store("w_qex", "f32x3", "d3.emitter_dir(#f32x3(1.0, 0.0, 0.0))");
            in.Store("w_qey", "f32x3", "d3.emitter_dir(#f32x3(0.0, 1.0, 0.0))");
            in.Store("w_qez", "f32x3", "d3.emitter_dir(#f32x3(0.0, 0.0, 1.0))");
        }
        if (actors) {
            // The actor's scale, with its random width drawn once; and the
            // turn it takes at its first step, none yet.
            in.Store("w_qas", "f32",
                     d.actorScaleRandom != 0.0f
                         ? F(d.actorScale) + " + " + F(d.actorScaleRandom) + " * rand(0.0, 1.0)"
                         : F(d.actorScale));
            in.Store("w_mq0", "f32x4", "#f32x4(0.0, 0.0, 0.0, 0.0)");
        }
        if (usesAxis || spin) {
            // The birth's unit axis: the emitter's X.
            in.Let("w_au0", "f32x3", "d3.emitter_dir(#f32x3(1.0, 0.0, 0.0))");
            in.Store("w_qau", "f32x3", "w_au0");
            in.Store("w_qax", "f32x3", "w_au0 - w_au0");
        }
        if (spin) {
            // A spinning quad's seat: the across frame of the camera at birth,
            // turned from then on (`SpinBirthSeat`).
            in.Store("w_qq", "f32x4", "d3.spin_seat(view.direction(0), w_au0)");
            const pd3::Path& axis = d.Channel(pd3::kChSpinAxis);
            if (d.Cap(pd3::kCapSpinAxis) && d.spinAxisConstant && !axis.nodes.empty()) {
                const Vector4f& a = axis.nodes[0].start;
                const f32 l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
                in.Store("w_qsx", "f32x3", l > pd3::kEpsilon ? V3(a.x / l, a.y / l, a.z / l) : "d3.sphere(1.0)");
            } else {
                in.Store("w_qsx", "f32x3", "d3.sphere(1.0)");
            }
            in.Store("w_qp16", "f32", "0.0");
        }
        if (d.Cap(pd3::kCapOrbit)) {
            in.Let("w_oph", "f32", "rand(0.0, 1.0)");
            in.Let("w_oa", "f32", "w_oph * 6.2831855");
            in.Store("w_qod", "f32x3", "#f32x3(radians.cos(w_oa), radians.sin(w_oa), 0.0)");
            in.Store("w_qp7", "f32", "0.0");
        }
        if (d.Cap(pd3::kCapRadial)) {
            in.Store("w_qrd", "f32x3", "w_born - w_born");
            in.Store("w_qp11", "f32", "0.0");
        }
        if (d.Cap(pd3::kCapTripleA)) {
            in.Store("w_qpa", "f32x3", "w_born - w_born");
            in.Store("w_qva", "f32x3", "w_born - w_born");
        }
        if (d.Cap(pd3::kCapTripleB)) {
            in.Store("w_qpb", "f32x3", "w_born - w_born");
            in.Store("w_qvb", "f32x3", "w_born - w_born");
        }
        if (d.Has(pd3::PrtFlag::RandomRoll)) {
            in.Let("w_rr", "f32", "rand(0.0, 1.0)");
            in.Store("w_qroll", "f32", "w_rr * 6.2831855");
        } else if (d.Cap(pd3::kCapRoll)) {
            in.Store("w_qroll", "f32", "0.0");
        }
        if (d.Cap(pd3::kCapRoll))
            in.Store("w_qp24", "f32", "0.0");
        WriteUvState(in, sheet);
        // A channel's own draw (`(channelId · seed, 666)`) is taken where the
        // step first reads it.
        in.Line(mortal ? "self.invLife = rcp(w_life);" : "self.invLife = 0.0;");
        in.Store("Enabled", "bool", "true");
        for (const u32 j : particleChildren) {
            in.Store("w_bk" + std::to_string(j), "f32", "0.0");
            in.Store("w_bc" + std::to_string(j), "i32x2", "#i32x2(0, 0)");
        }

        // ---- evolve: one `UpdateParticles` step, then the look.
        ev.Let("w_dt", "f32", "scene.dt");
        ev.Let("w_a1", "f32", ev.Read("w_qage", "f32") + " + w_dt");
        const std::string lf = ev.Read("w_qlife", "f32");
        const std::string sa = ev.Read("w_qsa", "f32");
        std::vector<std::string> kills;
        // A particle's own deaths, which fire its 3501; a release is not one.
        std::vector<std::string> deaths;
        if (mortal) {
            ev.Line("self.lifeRatio = w_a1 / " + lf + ";");
            deaths.push_back("(w_a1 >= " + lf + ")");
        }
        if (releases)
            kills.push_back("(" + sa + " + w_a1 >= " + F(sysLife) + ")");
        if (e_.laned) {
            ev.Let("w_lv", "f32", Lane(P));
            kills.push_back("(w_lv < -0.5)");
            if (persistent) {
                // The system's release: at its stop, or at its wind-down's end.
                const std::string stop = "(w_lv < " + ev.Read("w_qlv", "f32") + " - 0.0001)";
                if (windsDown) {
                    const std::string rl = ev.Read("w_qrl", "f32");
                    ev.Let("w_rl1", "f32", "select((" + rl + " > 100000000.0) & " + stop + ", w_a1 + " +
                                               F(d.emissionPeriod) + ", " + rl + ")");
                    ev.Store("w_qrl", "f32", "w_rl1");
                    kills.push_back("(w_a1 >= w_rl1)");
                } else {
                    kills.push_back(stop);
                }
            }
        }
        const std::string cell = WriteCell(ev, sheet, d, kills, deaths);
        if (!kills.empty()) {
            std::string all;
            for (const std::string& kill : kills)
                all += (all.empty() ? "" : " | ") + kill;
            ev.Line("self.kill(" + all + ");");
        }

        Clock pclk;
        pclk.tag = "p";
        pclk.time = "w_a1";
        pclk.period = lf;
        pclk.wrapped = !unwrapped;
        pclk.frameGuard = true;
        ev.Let("w_ea", "f32", sa + " + w_a1");
        const Clock eclk = emitterClock("e", "w_ea");
        const auto value = [&](i32 id) {
            const std::string r = particleDraw(id).empty() ? std::string() : ev.Read("w_r" + std::to_string(id), particleType(id));
            const pd3::Path& p = d.Channel(id);
            return PathValue(P, ev, n + "_" + std::to_string(id), p, p.components == 4 ? 4 : (p.components == 3 ? 3 : 1),
                             pclk, r, true);
        };

        // The system's place now, and the frame its local triple turns in.
        std::string sysPos = needsOrigin ? ev.Read("w_qso", "f32x3") : std::string("w_sp");
        const bool wantsSys = d.Cap(pd3::kCapOrbit) || d.Cap(pd3::kCapRadial) || carried ||
                              mode == pd3::PrtRenderMode::AcrossSystemXY || mode == pd3::PrtRenderMode::AcrossSystem ||
                              mode == pd3::PrtRenderMode::SystemStreak || d.Has(pd3::PrtFlag::KillRadius) ||
                              UsesDistanceDrivers(d);
        if (!needsOrigin && wantsSys)
            ev.Let("w_sp", "f32x3", "d3.origin_now()");
        const std::string pos0 = ev.Read("w_qpos", "f32x3");
        // The particle in the world, before this step.
        std::string world0 = pos0;
        if (carriedTurns) {
            ev.Let("w_w0", "f32x3", sysPos + " + d3.emitter_dir_now(" + pos0 + ")");
            world0 = "w_w0";
        } else if (carried) {
            ev.Let("w_w0", "f32x3", sysPos + " + " + pos0);
            world0 = "w_w0";
        }
        if (UsesDistanceDrivers(d)) {
            const auto ext = [&](const pd3::Path& p) {
                return p.nodes.empty() ? 0.0f : p.nodes[0].end.x;
            };
            ev.Let("w_rel", "f32x3", "(" + world0 + " - " + sysPos + ") * " + Scale3(1.0f / sim));
            const f32 e0 = ext(d.shapeExtent0);
            const f32 e1 = ext(d.shapeExtent1);
            ev.Let("w_dn", "f32", e0 > pd3::kEpsilon ? "sqrt(dot(w_rel, w_rel)) / " + F(e0) : std::string("0.0"));
            ev.Let("w_hn", "f32", e1 > pd3::kEpsilon ? "w_rel.z / " + F(e1) : std::string("0.0"));
        }

        // The motion models, in the engine's order, in `.prt` units.
        std::vector<std::string> steps;
        if (!solver && !actors)
            WriteMotion(P, ev, d, value, world0, sysPos, carried, steps, n);
        std::string disp = "w_disp";
        if (steps.empty()) {
            ev.Let("w_disp", "f32x3", pos0 + " - " + pos0);
        } else {
            std::string sum;
            for (const std::string& s : steps)
                sum += (sum.empty() ? "" : " + ") + s;
            ev.Let("w_disp", "f32x3", sum);
        }
        ev.Let("w_dw", "f32x3", disp + " * " + Scale3(sim));
        if (carriedTurns) {
            ev.Let("w_p1", "f32x3", pos0 + " + d3.to_emitter_now(w_dw)");
            ev.Let("w_w1", "f32x3", sysPos + " + d3.emitter_dir_now(w_p1)");
        } else if (carried) {
            ev.Let("w_p1", "f32x3", pos0 + " + w_dw");
            ev.Let("w_w1", "f32x3", sysPos + " + w_p1");
        } else {
            ev.Let("w_p1", "f32x3", pos0 + " + w_dw");
            ev.Let("w_w1", "f32x3", "w_p1");
        }
        ev.Store("w_qpos", "f32x3", "w_p1");
        if (d.Has(pd3::PrtFlag::KillRadius)) {
            ev.Let("w_kr", "f32x3", "w_w1 - " + sysPos);
            const f32 radius = d.maxDistance * sim;
            ev.Let("w_krd", "bool", "w_kr.x * w_kr.x + w_kr.y * w_kr.y > " + F(radius * radius));
            ev.Line("self.kill(w_krd);");
            deaths.push_back("w_krd");
        }
        if (usesAxis || spin) {
            // The step is the particle's axis, its unit only past the epsilon.
            const std::string au = ev.Read("w_qau", "f32x3");
            ev.Let("w_al2", "f32", "dot(w_disp, w_disp)");
            ev.Let("w_all", "f32", "sqrt(max(w_al2, 0.000000000001))");
            ev.Let("w_au1", "f32x3", "select(w_al2 > 0.000001, w_disp / w_all.xxx, " + au + ")");
            ev.Store("w_qau", "f32x3", "w_au1");
            ev.Store("w_qax", "f32x3", "w_disp");
        }

        WriteOrientation(P, ev, d, value);
        if (actors)
            WriteActorLook(P, ev, d, value, eclk, systemDraws, n, sysPos, carriedTurns);
        else
            WriteLook(P, ev, d, sheet, value, eclk, systemDraws, n, cell, camera, spin, usesAxis, sysPos);

        // The systems its particles start (§5.6), at the particle's place after
        // this step: 3500 once its age passes the delay, 3501 the step it dies.
        if (!particleChildren.empty()) {
            std::string died;
            for (const std::string& c : deaths)
                died += (died.empty() ? "" : " | ") + c;
            ev.Let("w_died", "bool", died.empty() ? std::string("false") : died);
            ev.Let("w_stp", "f32", "sqrt(dot(w_disp, w_disp))");
        }
        for (u32 c = 0; c < particleChildren.size(); ++c) {
            const u32 j = particleChildren[c];
            const D3CornLaunch& child = e_.launches[j];
            const std::string m = std::to_string(j);
            const std::string fired = ev.Read("w_bk" + m, "f32");
            if (child.message == pd3::kPrtMsgParticleDied)
                ev.Let("w_bgo" + m, "bool", "(" + fired + " < 0.5) & w_died");
            else
                ev.Let("w_bgo" + m, "bool", "(" + fired + " < 0.5) & (w_a1 >= " + F(child.delay) + ")");
            const std::string acc = ev.Read("w_bc" + m, "i32x2");
            ev.Let("w_bg" + m, "i32x3", "generate(" + acc + ", select(w_bgo" + m + ", 1.0, 0.0), 1.0, 0.0, 1.0)");
            std::vector<std::tuple<std::string, std::string, int>> sent = {{"w_w1", "w_w1", 0}};
            if (e_.laned)
                sent.emplace_back("w_lv", "w_lv", 0);
            if (child.ownerStep)
                sent.emplace_back("w_stp", "w_stp", 0);
            const std::string ck = AppendPayload(ev, ChildEvent(j), c, "w_bg" + m, "b" + m, sent);
            ev.Line(ChildEvent(j) + ".kick(" + ck + ");");
            ev.Store("w_bc" + m, "i32x2", "w_bg" + m + ".xy");
            ev.Store("w_bk" + m, "f32", "select(w_bgo" + m + ", 1.0, " + fired + ")");
            P.events += StartOf(j).Event(ChildEvent(j));
        }
        ev.Store("w_qage", "f32", "w_a1");

        // The renderer: an actor's model (the game makes one per particle,
        // `pkMeshPolicy::ProcessDrawCall`), or the quad.
        renderers_.Blank();
        if (actors) {
            renderers_.Open("renderer w_r" + n + " : Mesh");
            renderers_.Line("EnableRendering = true;");
            renderers_.Line("path = \"" + system.actorModel + "\";");
            renderers_.Close();
            P.bind = "bind w_r" + n + " {\n    \"Position\" -> Position;\n    \"w_msize\" -> SizeScale;\n"
                     "    \"w_morient\" -> Orientation;\n    \"Enabled\" -> Enabled;\n}\n";
            P.properties.insert(P.properties.begin(), "Renderers = [&w_r" + n + "];");
            if (!particleChildren.empty())
                P.properties.insert(P.properties.begin(), "Events = [];");
            return;
        }
        renderers_.Open("renderer w_r" + n + " : Billboard");
        renderers_.Line("Transparent = true;");
        renderers_.Line("Diffuse = true;");
        renderers_.Line("EnableRendering = true;");
        const bool atlas = sheet.columns * sheet.rows > 1;
        const std::string alphaMap = AlphaMap(sheet);
        const bool remaps = !alphaMap.empty();
        if (atlas)
            renderers_.Line("Atlas = true;");
        renderers_.Line("EnableSize2D = true;");
        if (sheet.softness > 0.0f)
            renderers_.Line("SoftParticles = true;");
        if (remaps)
            renderers_.Line("AlphaRemap = true;");
        renderers_.Line(std::string("BillboardingMode = ") + (camera ? "ScreenAligned" : "PlaneAligned") + ";");
        if (!sheet.blend.empty())
            renderers_.Line("Transparent.Type = " + sheet.blend + ";");
        if (!system.texturePath.empty())
            renderers_.Line("Diffuse.DiffuseMap = \"" + system.texturePath + "\";");
        if (atlas) {
            renderers_.Line("Atlas.Source = 1;");
            renderers_.Line("Atlas.SubDiv = (" + std::to_string(sheet.columns) + ", " + std::to_string(sheet.rows) + ");");
        }
        if (sheet.softness > 0.0f)
            renderers_.Line("SoftParticles.SoftnessDistance = " + F(sheet.softness * sim) + ";");
        if (remaps)
            renderers_.Line("AlphaRemap.AlphaMap = \"" + alphaMap + "\";");
        if (e_.launches[k].drawOrder != 0)
            renderers_.Line("DrawOrder = " + std::to_string(e_.launches[k].drawOrder) + ";");
        renderers_.Close();

        std::string bind = "bind w_r" + n + " {\n";
        bind += "    \"Position\" -> Position;\n";
        bind += "    \"w_size\" -> SizeScale2;\n";
        bind += "    \"Color\" -> Color;\n";
        if (camera) {
            bind += "    \"Rotation\" -> Rotation;\n";
        } else {
            bind += "    \"w_ax0\" -> Axis0;\n";
            bind += "    \"w_ax1\" -> Axis1;\n";
        }
        if (atlas)
            bind += "    \"w_cell\" -> TextureID;\n";
        if (remaps)
            bind += "    \"w_cursor\" -> Cursor;\n";
        bind += "    \"Enabled\" -> Enabled;\n";
        P.bind = bind + "}\n";
        P.properties.insert(P.properties.begin(), "Renderers = [&w_r" + n + "];");
        // Without the list cornsyrup drops the layer's `event` blocks.
        if (!particleChildren.empty())
            P.properties.insert(P.properties.begin(), "Events = [];");
    }

    static bool UsesDistanceDrivers(const pd3::EmitterDesc& d) {
        for (i32 id = 1; id <= pd3::kChRollRate; ++id) {
            const i32 mode = d.Channel(id).driver.mode;
            if (!d.Channel(id).nodes.empty() && (mode == 3 || mode == 6))
                return true;
        }
        return false;
    }

    /// The ring's live count: every batch whose death is still ahead.
    void WriteRingAlive(Program& ev) {
        static const char* kLane[4] = {"x", "y", "z", "w"};
        const std::string d0 = ev.Read("w_srd0", "f32x4");
        const std::string d1 = ev.Read("w_srd1", "f32x4");
        const std::string c0 = ev.Read("w_src0", "f32x4");
        const std::string c1 = ev.Read("w_src1", "f32x4");
        std::string alive = "0.0";
        for (u32 s = 0; s < kRingSlots; ++s) {
            const std::string d = (s < 4 ? d0 : d1) + "." + kLane[s % 4];
            const std::string c = (s < 4 ? c0 : c1) + "." + kLane[s % 4];
            ev.Let("w_rd" + std::to_string(s), "f32", d);
            ev.Let("w_rc" + std::to_string(s), "f32", c);
            alive += " + select(w_a1 < w_rd" + std::to_string(s) + ", w_rc" + std::to_string(s) + ", 0.0)";
        }
        ev.Let("w_alive", "f32", alive);
    }

    /// The frame's batch into the ring: the first spent slot, else merged into
    /// the latest-dying one.
    void WriteRingInsert(Program& ev) {
        ev.Let("w_has", "bool", "w_got > 0.5");
        std::string taken = "0.0";
        std::string latest = "w_rd0";
        for (u32 s = 1; s < kRingSlots; ++s)
            latest = "max(" + latest + ", w_rd" + std::to_string(s) + ")";
        ev.Let("w_rmax", "f32", latest);
        std::string merged = "0.0";
        std::array<std::string, kRingSlots> deaths;
        std::array<std::string, kRingSlots> counts;
        for (u32 s = 0; s < kRingSlots; ++s) {
            const std::string i = std::to_string(s);
            ev.Let("w_free" + i, "bool", "w_rd" + i + " <= w_a1");
            ev.Let("w_put" + i, "bool", "w_has & w_free" + i + " & (" + taken + " < 0.5)");
            ev.Let("w_tk" + i, "f32", "max(" + taken + ", select(w_free" + i + ", 1.0, 0.0))");
            taken = "w_tk" + i;
        }
        for (u32 s = 0; s < kRingSlots; ++s) {
            const std::string i = std::to_string(s);
            ev.Let("w_mg" + i, "bool", "w_has & (" + taken + " < 0.5) & (w_rd" + i + " == w_rmax) & (" + merged + " < 0.5)");
            ev.Let("w_mk" + i, "f32", "max(" + merged + ", select(w_mg" + i + ", 1.0, 0.0))");
            merged = "w_mk" + i;
            deaths[s] = "select(w_put" + i + ", w_death, select(w_mg" + i + ", max(w_rd" + i + ", w_death), w_rd" + i + "))";
            counts[s] = "select(w_put" + i + ", w_got, select(w_mg" + i + ", w_rc" + i + " + w_got, w_rc" + i + "))";
        }
        ev.Store("w_srd0", "f32x4", "#f32x4(" + deaths[0] + ", " + deaths[1] + ", " + deaths[2] + ", " + deaths[3] + ")");
        ev.Store("w_srd1", "f32x4", "#f32x4(" + deaths[4] + ", " + deaths[5] + ", " + deaths[6] + ", " + deaths[7] + ")");
        ev.Store("w_src0", "f32x4", "#f32x4(" + counts[0] + ", " + counts[1] + ", " + counts[2] + ", " + counts[3] + ")");
        ev.Store("w_src1", "f32x4", "#f32x4(" + counts[4] + ", " + counts[5] + ", " + counts[6] + ", " + counts[7] + ")");
    }

    /// The emitter shape's sample (`SampleShape`), `.prt` units, world axes.
    std::string WriteShape(Layer& P, Program& in, const pd3::EmitterDesc& d, const Clock& clk, const std::string& n,
                           const std::string& spoke, const std::string& phase) {
        const auto ends0 = [&]() { return Endpoints(P, in, n + "_x0", d.shapeExtent0, clk); };
        const auto ends1 = [&]() { return Endpoints(P, in, n + "_x1", d.shapeExtent1, clk); };
        switch (d.shape) {
        case pd3::Shape::SphereShell:
        case pd3::Shape::HemisphereShell: {
            const auto [lo, hi] = ends0();
            in.Let("w_sr", "f32", "d3.annulus(" + lo + ", " + hi + " - " + lo + ")");
            in.Let("w_sl", "f32x3", std::string(d.shape == pd3::Shape::SphereShell ? "d3.sphere" : "d3.hemisphere") +
                                        "(w_sr)");
            return "w_sl";
        }
        case pd3::Shape::Cylinder:
        case pd3::Shape::Ring: {
            const auto [lo, hi] = ends0();
            in.Let("w_sr", "f32", "d3.annulus(" + lo + ", " + hi + " - " + lo + ")");
            if (d.shape == pd3::Shape::Ring) {
                in.Let("w_sphi", "f32", phase + " + " + spoke + " * 6.2831855");
            } else {
                in.Let("w_su", "f32", "rand(0.0, 1.0)");
                in.Let("w_sphi", "f32", "w_su * 6.2831855");
            }
            const auto [zlo, zhi] = ends1();
            in.Let("w_sz", "f32", "d3.span(" + zlo + ", " + zhi + ")");
            in.Let("w_sc", "f32x3", "d3.circle(w_sr, w_sphi)");
            in.Let("w_sl", "f32x3", "#f32x3(w_sc.x, w_sc.y, w_sz)");
            return "w_sl";
        }
        case pd3::Shape::Box: {
            const auto [lo, hi] = VectorEnds(P, in, n + "_x2", d.shapeExtent2, clk);
            in.Let("w_blo", "f32x3", lo);
            in.Let("w_bhi", "f32x3", hi);
            in.Let("w_sl", "f32x3", "#f32x3(d3.span(w_blo.x, w_bhi.x), d3.span(w_blo.y, w_bhi.y), "
                                    "d3.span(w_blo.z, w_bhi.z))");
            return "w_sl";
        }
        default:
            // The point, and the model's surface, which the engine falls back
            // to the point from.
            return {};
        }
    }

    /// A particle's UV state at birth: the flip-book's first frame and rate,
    /// the moving stage's phase and speed (`MatTex_InitUvState`).
    void WriteUvState(Program& in, const D3CornSheet& s) {
        if (s.frames > 1) {
            const i32 span = std::max(s.flipRange, 0) + 1;
            in.Let("w_fu", "f32", "rand(0.0, 1.0)");
            in.Let("w_fs", "f32", "min(floor(w_fu * " + F(static_cast<f32>(span)) + "), " + F(static_cast<f32>(span - 1)) + ")");
            in.Store("w_qf0", "f32", "clamp(" + F(static_cast<f32>(s.flipBase)) + " + w_fs, 0.0, " +
                                         F(static_cast<f32>(s.flipCount - 1)) + ")");
            if (s.flipRateJitter != 0.0f) {
                in.Let("w_fj", "f32", "rand(0.0, 1.0)");
                in.Store("w_qfr", "f32", F(s.flipRate) + " + w_fj * " + F(s.flipRateJitter));
            } else {
                in.Store("w_qfr", "f32", F(s.flipRate));
            }
        }
        if (s.phases > 1) {
            if (s.phaseRandom) {
                in.Let("w_pu", "f32", "rand(0.0, 1.0)");
                in.Store("w_qs0", "f32", "w_pu");
            } else {
                in.Store("w_qs0", "f32", "0.0");
            }
            if (s.phaseJitter != 0.0f) {
                in.Let("w_pj", "f32", "rand(0.0, 1.0)");
                in.Store("w_qsp", "f32", "1.0 + w_pj * " + F(s.phaseJitter));
            } else {
                in.Store("w_qsp", "f32", "1.0");
            }
        }
    }

    /// The cell a particle draws this step (`StepUvStates`), and the
    /// flip-book's end, which retires it under bit 9.
    std::string WriteCell(Program& ev, const D3CornSheet& s, const pd3::EmitterDesc& d, std::vector<std::string>& kills,
                          std::vector<std::string>& deaths) {
        if (s.columns * s.rows <= 1)
            return {};
        std::string frame = "0.0";
        if (s.frames > 1) {
            const f32 length = static_cast<f32>(s.flipCount) - 0.0001f;
            ev.Let("w_fc0", "f32", ev.Read("w_qf0", "f32") + " + " + ev.Read("w_qfr", "f32") + " * w_a1");
            if (s.flipLoops) {
                ev.Let("w_fc", "f32", "select(w_fc0 > " + F(length) + ", w_fc0 - floor(w_fc0 / " + F(length) + ") * " +
                                          F(length) + ", w_fc0)");
            } else {
                ev.Let("w_fc", "f32", "min(w_fc0, " + F(length) + ")");
                if (d.Has(pd3::PrtFlag::FlipbookRetires)) {
                    kills.push_back("(w_fc0 > " + F(length) + ")");
                    deaths.push_back("(w_fc0 > " + F(length) + ")");
                }
            }
            ev.Let("w_ff", "f32", "clamp(floor(clamp(w_fc, 0.0, " + F(static_cast<f32>(s.flipCount - 1)) + ") / " +
                                      F(static_cast<f32>(s.frameStep)) + "), 0.0, " + F(static_cast<f32>(s.frames - 1)) + ")");
            frame = "w_ff";
        }
        std::string phase = "0.0";
        if (s.phases > 1 && s.phasePeriod > 0.0f) {
            ev.Let("w_ph0", "f32", ev.Read("w_qs0", "f32") + " + " + ev.Read("w_qsp", "f32") + " * w_a1 / " + F(s.phasePeriod));
            ev.Let("w_ph", "f32", s.phaseClamped ? "clamp(w_ph0, 0.0, 0.9999)" : "frac(w_ph0 - floor(w_ph0))");
            ev.Let("w_pk", "f32", "min(floor(w_ph * " + F(static_cast<f32>(s.phases)) + "), " +
                                      F(static_cast<f32>(s.phases - 1)) + ")");
            phase = "w_pk";
        }
        ev.Store("w_cell", "f32", frame + " * " + F(static_cast<f32>(s.phases)) + " + " + phase);
        return "w_cell";
    }

    /// The step's displacement terms (`StepParticle`), `.prt` units.
    template <class Value>
    void WriteMotion(Layer& P, Program& ev, const pd3::EmitterDesc& d, const Value& value, const std::string& world0,
                     const std::string& sysPos, bool carried, std::vector<std::string>& steps, const std::string& n) {
        (void)P;
        (void)n;
        const f32 inv = 1.0f / e_.simScale;
        // Orbit: the particle about the system, on the axis of ch10.
        if (d.Cap(pd3::kCapOrbit)) {
            const std::string axis = value(pd3::kChOrbitAxis);
            ev.Let("w_oax", "f32x3", axis.empty() ? V3(0, 0, 1) : "d3.unit_or(" + axis + ", #f32x3(0.0, 0.0, 1.0))");
            ev.Let("w_oq", "f32x4", "d3.arc(#f32x3(0.0, 0.0, 1.0), w_oax)");
            ev.Let("w_oqi", "f32x4", "w_oq * #f32x4(-1.0, -1.0, -1.0, 1.0)");
            ev.Let("w_orel", "f32x3", "(" + world0 + " - " + sysPos + ") * " + Scale3(inv));
            ev.Let("w_ol", "f32x3", "d3.qrot(w_oqi, w_orel)");
            ev.Let("w_olen", "f32", "sqrt(w_ol.x * w_ol.x + w_ol.y * w_ol.y)");
            ev.Let("w_olg", "f32", "max(w_olen, 0.000001)");
            const std::string od = ev.Read("w_qod", "f32x3");
            ev.Let("w_od1", "f32x3", "select(w_olen > 0.000001, #f32x3(w_ol.x / w_olg, w_ol.y / w_olg, 0.0), " + od + ")");
            ev.Store("w_qod", "f32x3", "w_od1");
            const std::string radSpeed = value(pd3::kChOrbitRadSpeed);
            const std::string radius = value(pd3::kChOrbitRadius);
            std::string radial = radSpeed.empty() ? "0.0" : radSpeed + " * 60.0 * w_dt";
            if (!radius.empty()) {
                const std::string prev = ev.Read("w_qp7", "f32");
                ev.Let("w_r7", "f32", radius);
                radial = "(" + radial + " + (w_r7 - " + prev + "))";
                ev.Store("w_qp7", "f32", "w_r7");
            }
            ev.Let("w_orad", "f32", radial);
            const std::string ang = value(pd3::kChOrbitAngSpeed);
            ev.Let("w_oan", "f32", ang.empty() ? std::string("0.0") : ang + " * 60.0 * w_dt");
            ev.Let("w_oca", "f32", "radians.cos(w_oan)");
            ev.Let("w_osa", "f32", "radians.sin(w_oan)");
            ev.Let("w_opl", "f32x3", "#f32x3(w_ol.x * w_oca - w_ol.y * w_osa - w_ol.x + w_od1.x * w_orad, "
                                     "w_ol.x * w_osa + w_ol.y * w_oca - w_ol.y + w_od1.y * w_orad, 0.0)");
            ev.Let("w_mo", "f32x3", "d3.qrot(w_oq, w_opl)");
            steps.push_back("w_mo");
        }
        // Radial: away from the system.
        if (d.Cap(pd3::kCapRadial)) {
            const std::string rd = ev.Read("w_qrd", "f32x3");
            ev.Let("w_rrel", "f32x3", world0 + " - " + sysPos);
            ev.Let("w_rl2", "f32", "dot(w_rrel, w_rrel)");
            ev.Let("w_rll", "f32", "sqrt(max(w_rl2, 0.000000000001))");
            ev.Let("w_rd1", "f32x3", "select(w_rl2 > 0.000000000001, w_rrel / w_rll.xxx, " + rd + ")");
            ev.Store("w_qrd", "f32x3", "w_rd1");
            const std::string speed = value(pd3::kChRadialSpeed);
            const std::string offset = value(pd3::kChRadialOffset);
            std::string amount = speed.empty() ? "0.0" : speed + " * 60.0 * w_dt";
            if (!offset.empty()) {
                const std::string prev = ev.Read("w_qp11", "f32");
                ev.Let("w_r11", "f32", offset);
                amount = "(" + amount + " + (w_r11 - " + prev + "))";
                ev.Store("w_qp11", "f32", "w_r11");
            }
            ev.Let("w_mr", "f32x3", "w_rd1 * (" + amount + ").xxx");
            steps.push_back("w_mr");
        }
        // The two kinematic triples: `(v·60 + ∫a)·dt` plus the offset's step.
        const auto triple = [&](const std::string& tag, i32 offsetId, i32 velocityId, i32 accelId) {
            std::string terms;
            const std::string velocity = value(velocityId);
            if (!velocity.empty())
                terms = velocity + " * #f32x3(60.0, 60.0, 60.0) * w_dt.xxx";
            const std::string offset = value(offsetId);
            if (!offset.empty()) {
                const std::string prev = ev.Read("w_qp" + tag, "f32x3");
                ev.Let("w_o" + tag, "f32x3", offset);
                terms += (terms.empty() ? "" : " + ") + ("(w_o" + tag + " - " + prev + ")");
                ev.Store("w_qp" + tag, "f32x3", "w_o" + tag);
            }
            const std::string accel = value(accelId);
            if (!accel.empty()) {
                const std::string va = ev.Read("w_qv" + tag, "f32x3");
                ev.Let("w_v" + tag, "f32x3", va + " + " + accel + " * #f32x3(3600.0, 3600.0, 3600.0) * w_dt.xxx");
                ev.Store("w_qv" + tag, "f32x3", "w_v" + tag);
                terms += (terms.empty() ? "" : " + ") + ("w_v" + tag + " * w_dt.xxx");
            }
            return terms;
        };
        if (d.Cap(pd3::kCapTripleA)) {
            const std::string terms = triple("a", pd3::kChOffsetA, pd3::kChVelocityA, pd3::kChAccelA);
            if (!terms.empty()) {
                ev.Let("w_ma", "f32x3", terms);
                steps.push_back("w_ma");
            }
        }
        if (d.Cap(pd3::kCapTripleB)) {
            const std::string terms = triple("b", pd3::kChOffsetB, pd3::kChVelocityB, pd3::kChAccelB);
            if (!terms.empty()) {
                ev.Let("w_mbl", "f32x3", terms);
                // The emitter's frame: its current one when the system carries
                // its particles (the carry refreshes it), else the birth's.
                if (carried) {
                    ev.Let("w_mb", "f32x3", "d3.emitter_dir_now(w_mbl)");
                } else {
                    const std::string ex = ev.Read("w_qex", "f32x3");
                    const std::string ey = ev.Read("w_qey", "f32x3");
                    const std::string ez = ev.Read("w_qez", "f32x3");
                    ev.Let("w_mb", "f32x3", ex + " * w_mbl.xxx + " + ey + " * w_mbl.yyy + " + ez + " * w_mbl.zzz");
                }
                steps.push_back("w_mb");
            }
        }
    }

    /// Roll in the quad's plane, and the spin of the seat
    /// (`StepOrientation`).
    template <class Value>
    void WriteOrientation(Layer& P, Program& ev, const pd3::EmitterDesc& d, const Value& value) {
        (void)P;
        if (d.Cap(pd3::kCapRoll)) {
            const std::string roll = ev.Read("w_qroll", "f32");
            const std::string rate = value(pd3::kChRollRate);
            const std::string angle = value(pd3::kChRollAngle);
            std::string step = rate.empty() ? "0.0" : rate + " * 60.0 * w_dt";
            if (!angle.empty()) {
                const std::string prev = ev.Read("w_qp24", "f32");
                ev.Let("w_r24", "f32", angle);
                step = "(" + step + " + (w_r24 - " + prev + "))";
                ev.Store("w_qp24", "f32", "w_r24");
            }
            ev.Let("w_roll", "f32", roll + " + " + step);
            ev.Store("w_qroll", "f32", "w_roll");
        } else if (d.Has(pd3::PrtFlag::RandomRoll)) {
            ev.Let("w_roll", "f32", ev.Read("w_qroll", "f32"));
        }
        if (d.Cap(pd3::kCapSpin)) {
            std::string axis = ev.Read("w_qsx", "f32x3");
            if (d.Cap(pd3::kCapSpinAxis) && !d.spinAxisConstant) {
                const std::string a = value(pd3::kChSpinAxis);
                if (!a.empty()) {
                    ev.Let("w_sx1", "f32x3", "d3.unit_or(" + a + ", " + axis + ")");
                    ev.Store("w_qsx", "f32x3", "w_sx1");
                    axis = "w_sx1";
                }
            }
            const std::string rate = value(pd3::kChSpinRate);
            const std::string angle = value(pd3::kChSpinAngle);
            std::string step = rate.empty() ? "0.0" : rate + " * 60.0 * w_dt";
            if (!angle.empty()) {
                // prev MINUS now: ch16's pair is the reversed one.
                const std::string prev = ev.Read("w_qp16", "f32");
                ev.Let("w_r16", "f32", angle);
                step = "(" + step + " + (" + prev + " - w_r16))";
                ev.Store("w_qp16", "f32", "w_r16");
            }
            const std::string q = ev.Read("w_qq", "f32x4");
            ev.Let("w_sq", "f32x4", "d3.qmul(d3.qaxis(" + axis + ", " + step + "), " + q + ")");
            ev.Let("w_sql", "f32", "sqrt(max(dot(w_sq, w_sq), 0.000000000001))");
            ev.Let("w_q1", "f32x4", "w_sq / w_sql.xxxx");
            ev.Store("w_qq", "f32x4", "w_q1");
        }
    }

    /// The opacity `ch5 · ch35` (`w_op`) and the size `ch1 · ch28 · ch34`
    /// (`w_sz`), which a quad and an actor read alike.
    template <class Value>
    void WriteOpacityAndSize(Layer& P, Program& ev, const pd3::EmitterDesc& d, const Value& value, const Clock& eclk,
                             const std::map<i32, std::string>& systemDraws, const std::string& n) {
        const auto systemValue = [&](i32 id) {
            const auto found = systemDraws.find(id);
            const std::string r = found != systemDraws.end() ? ev.Read(found->second, "f32") : std::string();
            return PathValue(P, ev, n + "_e" + std::to_string(id), d.Channel(id), 1, eclk, r, false);
        };
        const std::string opacity = value(pd3::kChScale);
        const std::string effect = systemValue(pd3::kChEffectScale);
        ev.Let("w_op", "f32", (opacity.empty() ? std::string("1.0") : opacity) + (effect.empty() ? "" : " * " + effect));
        const std::string size = value(pd3::kChSize);
        const std::string sizeScale = systemValue(pd3::kChSizeScale);
        ev.Let("w_sz", "f32", (size.empty() ? std::string("1.0") : size) + " * " + ev.Read("w_qbase", "f32") +
                                  (sizeScale.empty() ? "" : " * " + sizeScale));
    }

    /// An actor particle (`Emitter::StepChildren`): its model at its place,
    /// sized by `w_sz` times the actor's scale and turned as its render mode
    /// turns a spawned actor (`BuildChildOrientation`). The game draws the
    /// model without the particle's colour, so the opacity scales it instead:
    /// a fade-out shrinks it rather than holding it whole until it pops.
    template <class Value>
    void WriteActorLook(Layer& P, Program& ev, const pd3::EmitterDesc& d, const Value& value, const Clock& eclk,
                        const std::map<i32, std::string>& systemDraws, const std::string& n,
                        const std::string& sysPos, bool carriedTurns) {
        WriteOpacityAndSize(P, ev, d, value, eclk, systemDraws, n);
        Note("its particles are actors, which the game cannot fade: their opacity scales them");
        ev.Let("w_mshow", "bool", "(w_op >= 0.0019607844) & (w_sz > 0.0)");
        ev.Let("w_msz", "f32",
               "select(w_mshow, clamp(w_sz * " + ev.Read("w_qas", "f32") + ", 0.0001, 999.0) * min(w_op, 1.0), 0.0)");
        ev.Store("w_msize", "f32x3", "w_msz.xxx");
        ev.Store("Position", "f32x3", "w_w1");

        // The system's own turn, which a mode that writes nothing leaves.
        const std::string ex = ev.Read("w_qex", "f32x3");
        const std::string ey = ev.Read("w_qey", "f32x3");
        const std::string ez = ev.Read("w_qez", "f32x3");
        ev.Let("w_mqe", "f32x4", "d3.quat_from_axes(" + ex + ", " + ey + ", " + ez + ")");
        ev.Let("w_mfw", "f32x3", "view.direction(0)");
        const std::string fromSystem = "(w_w1 - " + sysPos + ")";
        // Each frame for the camera's modes, and for the emitter's while a
        // carry turns it; once, at the first step, for the rest.
        std::string q;
        bool latched = true;
        switch (d.renderMode) {
        case pd3::PrtRenderMode::CameraGated:
            q = "d3.child_facing(w_mfw, w_mqe)";
            latched = false;
            break;
        case pd3::PrtRenderMode::Vertical:
            ev.Let("w_mvn", "f32x3", "#f32x3(0.0 - w_mfw.x, 0.0 - w_mfw.y, 0.0)");
            q = "select(dot(w_mvn, w_mvn) > 0.000000000001, d3.child_gated(d3.unit_or(w_mvn, w_mvn), w_mqe), w_mqe)";
            latched = false;
            break;
        case pd3::PrtRenderMode::EmitterFrame:
            if (carriedTurns) {
                q = "d3.quat_from_axes(d3.emitter_dir_now(#f32x3(1.0, 0.0, 0.0)), "
                    "d3.emitter_dir_now(#f32x3(0.0, 1.0, 0.0)), d3.emitter_dir_now(#f32x3(0.0, 0.0, 1.0)))";
                latched = false;
            } else {
                q = "w_mqe";
            }
            break;
        case pd3::PrtRenderMode::Ground:
        case pd3::PrtRenderMode::GroundAlt:
            // With no terrain, the ground's normal is world up.
            q = "d3.qmul(d3.arc(" + ez + ", #f32x3(0.0, 0.0, 1.0)), w_mqe)";
            break;
        case pd3::PrtRenderMode::SystemStreak:
            q = "d3.child_gated(d3.pick_axis(" + fromSystem + ", " + ex + "), w_mqe)";
            break;
        case pd3::PrtRenderMode::AcrossSystem:
            q = "d3.child_across(d3.pick_axis(" + fromSystem + ", " + ex + "), w_mqe)";
            break;
        case pd3::PrtRenderMode::AcrossSystemXY:
            ev.Let("w_mfs", "f32x3", fromSystem);
            q = "d3.child_across(d3.pick_axis(#f32x3(w_mfs.x, w_mfs.y, 0.0), " + ex + "), w_mqe)";
            break;
        case pd3::PrtRenderMode::AcrossCameraXY:
            q = "d3.child_across(d3.pick_axis(#f32x3(0.0 - w_mfw.x, 0.0 - w_mfw.y, 0.0), " + ex + "), w_mqe)";
            break;
        case pd3::PrtRenderMode::AxisStreak:
        case pd3::PrtRenderMode::AxisUpright:
            Note("its actors turn along the emitter's X, not their birth velocity");
            q = "d3.child_gated(d3.pick_axis(" + ex + ", " + ex + "), w_mqe)";
            break;
        case pd3::PrtRenderMode::AcrossAxis:
            Note("its actors turn along the emitter's X, not their birth velocity");
            q = "d3.child_across(d3.pick_axis(" + ex + ", " + ex + "), w_mqe)";
            break;
        default:
            q = "w_mqe";
            break;
        }
        if (latched) {
            const std::string held = ev.Read("w_mq0", "f32x4");
            ev.Let("w_mq", "f32x4", "select(dot(" + held + ", " + held + ") > 0.5, " + held + ", " + q + ")");
            ev.Store("w_mq0", "f32x4", "w_mq");
        } else {
            ev.Let("w_mq", "f32x4", q);
        }
        ev.Store("w_morient", "orientation", "transmute::<orientation>(w_mq)");
    }

    /// Colour, opacity, size and the quad (`StepAppearance`, `BuildGeometry`).
    template <class Value>
    void WriteLook(Layer& P, Program& ev, const pd3::EmitterDesc& d, const D3CornSheet& s, const Value& value,
                   const Clock& eclk, const std::map<i32, std::string>& systemDraws, const std::string& n,
                   const std::string& cell, bool camera, bool spin, bool usesAxis, const std::string& sysPos) {
        (void)cell;
        const f32 sim = e_.simScale;
        const std::string colour = value(pd3::kChColor);
        ev.Let("w_rgb", "f32x3", colour.empty() ? V3(1, 1, 1) : colour);
        WriteOpacityAndSize(P, ev, d, value, eclk, systemDraws, n);
        const std::string ratio = value(pd3::kChHeightRatio);
        ev.Let("w_hr", "f32", ratio.empty() ? std::string("1.0") : ratio);

        // A zero opacity byte draws nothing (`D3OpacityByte`): the quad is
        // hidden by its size, Enabled stays constant (the game overruns its
        // page on a computed one).
        ev.Let("w_hx", "f32", "w_sz * " + F(0.5f * sim));
        ev.Let("w_show", "bool", "(w_op >= 0.0019607844) & (w_hx > 0.0)");
        ev.Store("w_size", "f32x2", "#f32x2(select(w_show, w_hx, 0.0), select(w_show, w_hx * w_hr * " + F(s.aspect) +
                                        ", 0.0))");

        // The colour lane: the vertex colour where the chain keeps it, times
        // the chain's gains.
        std::string rgb = s.colourFromVertex ? std::string("w_rgb") : V3(1, 1, 1);
        if (s.colourTimesAlpha)
            rgb = "(" + rgb + " * w_op.xxx)";
        ev.Let("w_crgb", "f32x3", rgb + " * " + Scale3(s.colourGain));
        // The alpha lane stays within 1; the chain's gain and its clamp are
        // the map's.
        const std::string alphaMap = AlphaMap(s);
        std::string alpha = s.alphaFromVertex ? std::string("w_op") : std::string("1.0");
        if (alphaMap.empty() && s.alphaMapGain > 1.0f) {
            alpha += " * " + F(s.alphaMapGain);
            Note("its alpha's gain is not clamped: the export writes no textures");
        }
        if (s.erosion && alphaMap.empty())
            Note("its dissolve tail is not written: the export writes no textures");
        if (!alphaMap.empty()) {
            const CornGeneratedTexture map = D3AlphaLutFor(s.alphaMapGain);
            if (std::find(generated_.begin(), generated_.end(), map) == generated_.end())
                generated_.push_back(map);
            if (!s.erosion)
                ev.Store("w_cursor", "f32", F(0.5f / 256.0f)); // row 0, no tail
        }
        if (s.erosion && !alphaMap.empty()) {
            // The dissolve tail (`ps_legacy`), `pow(alpha, 10·ch6)` on the
            // chain's alpha, is AlphaRemap's map over (alpha, ch6). The map
            // reads the sheet's alpha times this one, so a vertex alpha the
            // tail comes before rides in as its (1/e)th power.
            const std::string e6 = value(pd3::kChAlpha);
            ev.Let("w_e6", "f32", "clamp(" + (e6.empty() ? std::string("1.0") : e6) + ", 0.0, 1.0)");
            ev.Let("w_eex", "f32", "w_e6 * 10.0");
            if (s.alphaFromVertex && !s.erosionVertexFirst) {
                ev.Let("w_eva", "f32",
                       "select(w_eex > 0.0001, exp2(log2(max(w_op, 0.000001)) / max(w_eex, 0.0001)), w_op)");
                alpha = "w_eva";
            }
            // Onto row centres: row `y` is the exponent `10·y/255`.
            ev.Store("w_cursor", "f32", "(w_e6 * 255.0 + 0.5) / 256.0");
        }
        ev.Store("Color", "f32x4", "#f32x4(w_crgb.x, w_crgb.y, w_crgb.z, " + alpha + ")");
        if (d.Has(pd3::PrtFlag::GroundTint))
            Note("its ground tint (black with no scene) is not written");

        // Where it is drawn.
        ev.Store("Position", "f32x3", "w_w1");
        const std::string roll = d.Cap(pd3::kCapRoll) || d.Has(pd3::PrtFlag::RandomRoll) ? "w_roll" : std::string();
        if (camera) {
            ev.Store("Rotation", "f32", roll.empty() ? std::string("0.0") : roll);
            return;
        }

        // The frame, mode by mode (`BuildQuadFrame`), the seat where it fails.
        const pd3::PrtRenderMode mode = d.renderMode;
        ev.Let("w_fw", "f32x3", "view.direction(0)");
        std::string right;
        std::string up;
        std::string ok = "true";
        const auto seatRight = [&]() { return spin ? "d3.qrot(w_q1, #f32x3(1.0, 0.0, 0.0))" : ev.Read("w_qex", "f32x3"); };
        const auto seatUp = [&]() { return spin ? "d3.qrot(w_q1, #f32x3(0.0, 1.0, 0.0))" : ev.Read("w_qey", "f32x3"); };
        const std::string fromSystem = "(w_w1 - " + sysPos + ")";
        (void)usesAxis;
        switch (mode) {
        case pd3::PrtRenderMode::AxisStreak:
        case pd3::PrtRenderMode::SystemStreak: {
            ev.Let("w_fn", "f32x3", "d3.pick_axis(" + std::string(mode == pd3::PrtRenderMode::AxisStreak ? "w_disp" : fromSystem) +
                                        ", w_au1)");
            ev.Let("w_fok", "bool", "d3.frames_ok(w_fn, w_fw)");
            right = "d3.along_right(w_fn, w_fw, -1.0)";
            up = "w_fn";
            ok = "w_fok";
            break;
        }
        case pd3::PrtRenderMode::AxisUpright:
            ev.Let("w_fn", "f32x3", "d3.pick_axis(w_disp, w_au1)");
            ev.Let("w_fok", "bool", "d3.frames_ok(w_fn, #f32x3(0.0, 0.0, 1.0))");
            right = "d3.along_right(w_fn, #f32x3(0.0, 0.0, 1.0), 1.0)";
            up = "w_fn";
            ok = "w_fok";
            break;
        case pd3::PrtRenderMode::AcrossAxis:
        case pd3::PrtRenderMode::AcrossSystemXY:
        case pd3::PrtRenderMode::AcrossSystem:
        case pd3::PrtRenderMode::AcrossCameraXY: {
            std::string candidate = "w_disp";
            if (mode == pd3::PrtRenderMode::AcrossSystemXY) {
                ev.Let("w_fsy", "f32x3", fromSystem);
                candidate = "#f32x3(w_fsy.x, w_fsy.y, 0.0)";
            } else if (mode == pd3::PrtRenderMode::AcrossSystem) {
                candidate = fromSystem;
            } else if (mode == pd3::PrtRenderMode::AcrossCameraXY) {
                candidate = "#f32x3(0.0 - w_fw.x, 0.0 - w_fw.y, 0.0)";
            }
            ev.Let("w_fn", "f32x3", "d3.pick_axis(" + candidate + ", w_au1)");
            ev.Let("w_fok", "bool", "d3.frames_ok(w_fn, #f32x3(0.0, 0.0, 1.0))");
            right = "d3.across_right(w_fn)";
            up = "d3.across_up(w_fn)";
            ok = "w_fok";
            break;
        }
        case pd3::PrtRenderMode::EmitterFrame:
            right = ev.Read("w_qey", "f32x3");
            up = ev.Read("w_qez", "f32x3");
            break;
        case pd3::PrtRenderMode::Ground: {
            // The emitter's frame turned so its up is the ground's: with no
            // terrain, world up.
            const std::string ex = ev.Read("w_qex", "f32x3");
            const std::string ey = ev.Read("w_qey", "f32x3");
            const std::string ez = ev.Read("w_qez", "f32x3");
            ev.Let("w_garc", "f32x4", "d3.arc(" + ez + ", #f32x3(0.0, 0.0, 1.0))");
            right = "d3.qrot(w_garc, " + ex + ")";
            up = "d3.qrot(w_garc, " + ey + ")";
            break;
        }
        case pd3::PrtRenderMode::Vertical:
            right = "d3.vertical_right(w_fw)";
            up = "#f32x3(0.0, 0.0, 1.0)";
            break;
        case pd3::PrtRenderMode::Unoriented:
            if (!spin) {
                right = "#f32x3(1.0, 0.0, 0.0)";
                up = "#f32x3(0.0, 1.0, 0.0)";
                break;
            }
            [[fallthrough]];
        default:
            right = seatRight();
            up = seatUp();
            break;
        }
        if (ok != "true") {
            ev.Let("w_fr", "f32x3", "select(" + ok + ", " + right + ", " + seatRight() + ")");
            ev.Let("w_fu", "f32x3", "select(" + ok + ", " + up + ", " + seatUp() + ")");
        } else {
            ev.Let("w_fr", "f32x3", right);
            ev.Let("w_fu", "f32x3", up);
        }
        std::string r = "w_fr";
        std::string u = "w_fu";
        if (!roll.empty()) {
            ev.Let("w_rc", "f32", "radians.cos(" + roll + ")");
            ev.Let("w_rs", "f32", "radians.sin(" + roll + ")");
            ev.Let("w_fr2", "f32x3", "w_fr * w_rc.xxx + w_fu * w_rs.xxx");
            ev.Let("w_fu2", "f32x3", "w_fu * w_rc.xxx - w_fr * w_rs.xxx");
            r = "w_fr2";
            u = "w_fu2";
        }
        // Plane-aligned: Axis0 the up, Axis1 the normal `right x up`.
        ev.Store("w_ax0", "f32x3", u);
        ev.Store("w_ax1", "f32x3", "cross(" + r + ", " + u + ")");
    }

    // --- the files -----------------------------------------------------------

    std::string EffectText() const {
        CfxWriter w;
        w.Line("// Generated by WhiteoutFlakes from a Diablo III effect");
        w.Line("// (D3_CORN_EXPORT_DESIGN.md). Rebuild with: cornsyrup build <this>.cfxb <out>.pkb");
        w.Open("header");
        w.Line("format = \"cfx/1\";");
        w.Line("cfx_version = 100;");
        w.Line("family = Warcraft3;");
        w.Line("LayerGraphCompileCache = &graph;");
        w.Line("AttributeFlatList = &attrs;");
        w.Close();
        w.Open("attributes");
        std::set<std::string> attributes = gate_.attributes;
        for (const Layer& L : sys_)
            attributes.insert(L.attributes.begin(), L.attributes.end());
        for (const Layer& L : part_)
            attributes.insert(L.attributes.begin(), L.attributes.end());
        for (const std::string& a : attributes) {
            w.Open("\"" + a + "\" : f32");
            w.Line("default = (1, 0, 0, 0);");
            w.Close();
        }
        w.Close();
        w.Open("graph");
        w.Line("coordsys = (1, 5, 3, 1);");
        w.Line("spawn &w_root;");
        w.Line("&w_root emits \"Signal\" -> &w_gate;");
        for (u32 k = 0; k < e_.launches.size(); ++k) {
            const std::string n = std::to_string(k);
            const D3CornLaunch& l = e_.launches[k];
            if (l.parent < 0) {
                w.Line("&w_gate emits \"__e_S" + n + "\" -> &w_sys" + n + ";");
            } else {
                const bool bySystem = l.message == pd3::kPrtMsgSpawned || l.message == pd3::kPrtMsgStopping;
                w.Line(std::string(bySystem ? "&w_sys" : "&w_part") + std::to_string(l.parent) + " emits \"" +
                       ChildEvent(k) + "\" -> &w_sys" + n + ";");
            }
            w.Line("&w_sys" + n + " emits \"__e_P" + n + "\" -> &w_part" + n + ";");
        }
        w.Line("entry;");
        w.Line("entry \"Root\" fires &w_root.\"Signal\";");
        w.Close();
        return w.Text();
    }

    static std::string FunctionsText() {
        return "// The `d3` library, beside the bundle: cornsyrup.exe resolves it from here.\n"
               "import \"../cfxlib/d3/root.cfx\";\n"
               "import \"../cfxlib/d3/path.cfx\";\n"
               "import \"../cfxlib/d3/space.cfx\";\n"
               "import \"../cfxlib/d3/frame.cfx\";\n";
    }

    std::string CodeText() const {
        CfxWriter w;
        w.Open("layer w_root extends d3.Root");
        w.Line("using { \"_sd_eventStream\" = w_sd0; }");
        w.Close();
        w.Blank();
        WriteLayer(w, "w_gate", gate_);
        for (u32 k = 0; k < e_.launches.size(); ++k) {
            w.Blank();
            WriteLayer(w, "w_sys" + std::to_string(k), sys_[k]);
            w.Blank();
            WriteLayer(w, "w_part" + std::to_string(k), part_[k]);
        }
        return w.Text();
    }

    const D3CornEffect& e_;
    Layer gate_;
    std::vector<Layer> sys_;
    std::vector<Layer> part_;
    CfxWriter samplers_ = [] {
        CfxWriter w;
        w.Open("sampler w_sd0 : EventStream");
        w.Line("Times = [0];");
        w.Close();
        return w;
    }();
    CfxWriter renderers_;
    std::set<std::string> curves_;
    std::set<std::pair<u32, i32>> emitterDraws_;
    std::set<std::pair<u32, i32>> particleDraws_;
    std::vector<std::string> notes_;
    std::vector<CornGeneratedTexture> generated_;
    /// The launch being written's mode-1 driver t, and where a program reads
    /// it at run time instead.
    f32 spawnT_ = 1.0f;
    std::map<const Program*, std::function<std::string(Program&)>> spawnTOf_;
};

} // namespace

std::span<const CfxLibraryFile> D3CfxLibrary() {
    static const std::array<CfxLibraryFile, 4> kFiles = {{
        {"d3/root.cfx", Text(cfxlib::kD3_root_Cfx)},
        {"d3/path.cfx", Text(cfxlib::kD3_path_Cfx)},
        {"d3/space.cfx", Text(cfxlib::kD3_space_Cfx)},
        {"d3/frame.cfx", Text(cfxlib::kD3_frame_Cfx)},
    }};
    return kFiles;
}

std::string D3CornRefusal(const D3CornSystem& system) {
    const pd3::EmitterDesc& d = *system.desc;
    if (pd3::EmitsActors(d.systemType) && (!d.SpawnsChildActors() || system.actorModel.empty()))
        return "every emission of it is an actor (system type " + std::to_string(static_cast<i32>(d.systemType)) +
               ") and the actor's model is not exported";
    if (!system.actorModel.empty())
        return {};
    if (!pd3::SimulatesParticles(d.systemType))
        return "its system type " + std::to_string(static_cast<i32>(d.systemType)) + " is clutter or foliage";
    if (system.sheet.distortion)
        return "it draws into the distortion pass";
    return {};
}

D3CornBundleText WriteD3CornBundle(const D3CornEffect& effect) {
    return Writer(effect).Write();
}

} // namespace whiteout::flakes
