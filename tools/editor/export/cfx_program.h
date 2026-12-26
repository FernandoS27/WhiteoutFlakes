#pragma once

// ============================================================================
// The pieces a generated CFX layer is assembled from: a program's `needs` and
// statements, a layer's properties, samplers, events and binds, a payload's
// fields, and the chain that kicks one. Shared by the writers that build whole
// effects (Diablo III's, StarCraft II's).
// ============================================================================

#include "cfx_text.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace whiteout::flakes::cfx {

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

inline bool Kills(const Program& p) {
    return std::any_of(p.lines.begin(), p.lines.end(),
                       [](const std::string& l) { return l.find("self.kill(") != std::string::npos; });
}

/// A layer that calls `self.kill` needs `metaData` and `NeedsEvolveOnDeath`,
/// or the game's kill does nothing (M2_CORN_EMITTER_DESIGN.md §17).
inline std::vector<std::string> Properties(const Layer& L) {
    std::vector<std::string> out = L.properties;
    if (Kills(L.init) || Kills(L.evolve))
        for (const char* p : {"NeedsEvolveOnDeath;", "metaData;"})
            if (std::find(out.begin(), out.end(), p) == out.end())
                out.push_back(p);
    return out;
}

inline std::vector<std::string> Lines(const std::string& text) {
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

/// The curves and the attributes @p L's programs read, in its `properties`.
inline void WriteBindings(CfxWriter& w, const Layer& L) {
    for (const auto& [sname, handle] : L.samplers)
        w.Line("sampler \"" + sname + "\" : Curve = &" + handle + ";");
    for (const std::string& a : L.attributes)
        w.Line("attrib \"__a_" + a + "\";");
}

inline void WriteLayer(CfxWriter& w, const std::string& name, const Layer& L) {
    w.Open("layer " + name);
    w.Open("properties");
    for (const std::string& p : Properties(L))
        w.Line(p);
    WriteBindings(w, L);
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
inline std::string AppendPayload(Program& ev, const std::string& event, u32 slot, const std::string& gen,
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

} // namespace whiteout::flakes::cfx
