#include "corn_effect_pack.h"

#include "cfx_text.h"
#include "cfx_tree.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <string_view>
#include <utility>

namespace whiteout::flakes {

namespace {

/// The name every writer gives the layer its effect starts from, and its event.
constexpr std::string_view kRoot = "w_root";
constexpr std::string_view kSignal = "Signal";
constexpr std::string_view kStream = "w_sd0";

/// How far off, in seconds, an effect that is not named looks for its signal.
constexpr std::string_view kAway = "1000.0";

CfxNode Line(std::string text) {
    return {std::move(text), false, {}};
}

CfxNode Head(std::string text) {
    return {std::move(text), true, {}};
}

/// One effect on its way into the pack.
struct Part {
    u32 table = 0;
    std::string suffix; ///< On every name of its own.
    f32 first = 0.0f;   ///< Its rows, first to last.
    f32 last = 0.0f;
    CfxTree code, samplers, renderers;
    std::vector<std::string> links; ///< Its graph's `emits` lines, the root's aside.
    std::string starts;             ///< The layer its root starts.
    std::vector<std::string> attributes;
    CfxTree declared; ///< Its `attributes`.
    /// What its root hands on, in order, and the root's own statements that
    /// work it out: an emitter whose first update is owed to it (`RootKeyed`).
    std::vector<std::string> payload;
    std::vector<std::string> statements;
    std::vector<std::string> needs;
    std::vector<std::string> curves; ///< The samplers those read, bound.
};

/// `&<root> emits "Signal" -> &<layer>;`: the layer; empty when it is another line.
std::string StartedBy(std::string_view line) {
    const std::string head = "&" + std::string(kRoot) + " emits \"" + std::string(kSignal) + "\" -> &";
    if (!line.starts_with(head) || !line.ends_with(';'))
        return {};
    return std::string(line.substr(head.size(), line.size() - head.size() - 1));
}

/// `<name> : <type>...`, the name, of a payload field or a `needs` line.
std::string FieldName(std::string_view line) {
    if (line.starts_with('"'))
        line.remove_prefix(1);
    std::size_t end = 0;
    while (end < line.size() && line[end] != '"' && line[end] != ' ')
        ++end;
    return std::string(line.substr(0, end));
}

/// Takes the root out of @p part; false when it is not one the libraries give.
bool TakeRoot(Part& part) {
    const auto root = std::find_if(part.code.begin(), part.code.end(),
                                   [](const CfxNode& n) { return CfxHeadName(n.text, "layer") == kRoot; });
    if (root == part.code.end())
        return false;
    const bool keyed = root->text.ends_with(".RootKeyed");
    if (!keyed && !root->text.ends_with(".Root"))
        return false;
    const std::string binds = "using { \"_sd_eventStream\" = " + std::string(kStream) + "; }";
    bool bound = false;
    for (const CfxNode& kid : root->kids) {
        if (kid.text == binds) {
            bound = true;
        } else if (keyed && kid.block && kid.text == "properties") {
            for (const CfxNode& line : kid.kids) {
                if (line.text.starts_with("sampler "))
                    part.curves.push_back(line.text);
                else if (line.text.starts_with("attrib "))
                    part.attributes.push_back(line.text);
                else
                    return false;
            }
        } else if (keyed && kid.block && kid.text == "init") {
            for (const CfxNode& line : kid.kids) {
                if (line.block && line.text == "needs")
                    for (const CfxNode& need : line.kids)
                        part.needs.push_back(need.text);
                else if (line.block)
                    return false;
                else
                    part.statements.push_back(line.text);
            }
        } else {
            return false;
        }
    }
    // Its signal, once at the start: what the pack's root has to be.
    const auto stream = std::find_if(part.samplers.begin(), part.samplers.end(), [](const CfxNode& n) {
        return CfxHeadName(n.text, "sampler") == kStream;
    });
    if (!bound || stream == part.samplers.end() || !stream->text.ends_with(" : EventStream") ||
        stream->kids.size() != 1 || stream->kids.front().text != "Times = [0];")
        return false;
    part.samplers.erase(stream);
    part.code.erase(root);

    // A layer made of a template names what it binds in a form not read here.
    for (const CfxNode& layer : part.code)
        for (const CfxNode& kid : layer.kids)
            if (kid.text.starts_with("using "))
                return false;

    // The layer it starts says what it is handed.
    const auto started = std::find_if(part.code.begin(), part.code.end(), [&](const CfxNode& n) {
        return CfxHeadName(n.text, "layer") == part.starts;
    });
    if (started == part.code.end())
        return false;
    if (const CfxNode* fields = started->Block("root"))
        for (const CfxNode& field : fields->kids) {
            if (field.text.find(" : f32 = ") == std::string::npos)
                return false;
            part.payload.push_back(FieldName(field.text));
        }
    return keyed == !part.payload.empty();
}

/// @p bundle as a part; nothing when its form is not known. @p frame is its `coordsys`.
std::optional<Part> ReadPart(const CfxBundle& bundle, std::string& frame) {
    Part part;
    CfxTree effect;
    for (const auto& [file, text] : bundle.files) {
        if (file == "functions.cfx")
            continue;
        std::optional<CfxTree> tree = ReadCfx(text);
        if (!tree)
            return std::nullopt;
        if (file == "code.cfx")
            part.code = std::move(*tree);
        else if (file == "samplers.cfx")
            part.samplers = std::move(*tree);
        else if (file == "renderers.cfx")
            part.renderers = std::move(*tree);
        else if (file == "effect.cfx")
            effect = std::move(*tree);
        else
            return std::nullopt;
    }
    const CfxNode* graph = CfxBlock(effect, "graph");
    const CfxNode* attributes = CfxBlock(effect, "attributes");
    if (graph == nullptr || attributes == nullptr)
        return std::nullopt;
    part.declared = attributes->kids;
    const std::string root = "&" + std::string(kRoot);
    for (const CfxNode& line : graph->kids) {
        if (line.text.starts_with("coordsys = "))
            frame = line.text;
        else if (const std::string started = StartedBy(line.text); !started.empty())
            part.starts = started;
        else if (line.text.find(" emits ") != std::string::npos && !line.text.starts_with(root + " "))
            part.links.push_back(line.text);
        else if (line.text != "spawn " + root + ";" && line.text != "entry;" &&
                 line.text != "entry \"Root\" fires " + root + ".\"" + std::string(kSignal) + "\";")
            return std::nullopt;
    }
    if (part.starts.empty() || !TakeRoot(part))
        return std::nullopt;
    return part;
}

/// Every name @p part gives something of its own, with its suffix, wherever it stands.
void Suffix(Part& part) {
    std::set<std::string, std::less<>> names;
    for (const CfxNode& n : part.code)
        names.insert(CfxHeadName(n.text, "layer"));
    for (const CfxNode& n : part.samplers)
        names.insert(CfxHeadName(n.text, "sampler"));
    for (const CfxNode& n : part.renderers)
        names.insert(CfxHeadName(n.text, "renderer"));
    names.erase("");

    // `&name`, and the name a head declares or a `bind` is of.
    const auto references = [&](std::string& text, bool head) {
        std::string out;
        std::size_t at = 0;
        const std::size_t declared = head ? text.find(' ') : std::string::npos;
        while (at < text.size()) {
            out += text[at];
            const bool here = text[at] == '&' || at == declared;
            ++at;
            if (!here)
                continue;
            const std::string name = CfxHeadName("x " + text.substr(at), "x");
            out += name;
            at += name.size();
            if (names.contains(name))
                out += part.suffix;
        }
        text = std::move(out);
    };
    const std::function<void(CfxNode&, bool)> walk = [&](CfxNode& node, bool top) {
        references(node.text, node.block && (top || node.text.starts_with("bind ")));
        for (CfxNode& kid : node.kids)
            walk(kid, false);
    };
    for (CfxTree* tree : {&part.code, &part.samplers, &part.renderers})
        for (CfxNode& node : *tree)
            walk(node, true);
    for (std::string& line : part.links)
        references(line, false);
    for (std::string& line : part.curves)
        references(line, false);
    if (names.contains(part.starts))
        part.starts += part.suffix;

    // The root's own statements run beside the other parts', so each of their
    // locals is the part's too. The writers' names all start with `w_`.
    const auto local = [&](std::string_view word) -> std::optional<std::string> {
        if (!word.starts_with("w_") || word.ends_with(part.suffix))
            return std::nullopt;
        return std::string(word) + part.suffix;
    };
    for (std::vector<std::string>* lines : {&part.statements, &part.needs, &part.curves})
        for (std::string& line : *lines)
            line = RenameCfx(line, local);
}

/// The one root: it finds the effect its node's row is of, and starts it.
CfxNode Root(const std::vector<Part>& parts, CornLane lane) {
    const auto event = [](const Part& p) { return std::string(kSignal) + p.suffix; };
    const auto named = [](const Part& p) {
        return "(w_n > " + CfxFloat(p.first - 0.5f) + ") & (w_n < " + CfxFloat(p.last + 0.5f) + ")";
    };
    // The most any effect is handed: each field holds the named effect's.
    std::vector<std::string> fields;
    for (const Part& p : parts)
        for (const std::string& field : p.payload)
            if (std::find(fields.begin(), fields.end(), field) == fields.end())
                fields.push_back(field);

    CfxNode root = Head("layer " + std::string(kRoot));
    CfxNode properties = Head("properties");
    properties.kids = {Line("Events = [];"), Line("NeedsEvolveOnDeath;"),
                       Line("sampler \"EventStream\" : EventStream = &" + std::string(kStream) + ";")};
    std::set<std::string> attributes = {"attrib \"__a_" + CornLaneAttribute(lane) + "\";"};
    for (const Part& p : parts)
        attributes.insert(p.attributes.begin(), p.attributes.end());
    for (const std::string& a : attributes)
        properties.kids.push_back(Line(a));
    for (const Part& p : parts)
        for (const std::string& curve : p.curves)
            properties.kids.push_back(Line(curve));
    root.kids.push_back(std::move(properties));
    for (const Part& p : parts) {
        if (p.payload.empty()) {
            root.kids.push_back(Line("event " + event(p) + ";"));
            continue;
        }
        CfxNode e = Head("event " + event(p));
        for (const std::string& field : p.payload)
            e.kids.push_back(Line(field + " : f32 = 0;"));
        root.kids.push_back(std::move(e));
    }
    // What the file's one entry names: it starts nothing, whoever fires it.
    root.kids.push_back(Line("event " + std::string(kSignal) + ";"));
    root.kids.push_back(Line("root;"));

    const std::string row = "let w_n : f32 = " + CornLaneRead(lane) + ";";
    CfxNode init = Head("init");
    CfxNode initNeeds = Head("needs");
    initNeeds.kids = {Line("\"w_seen\" : f32;"), Line("\"w_acc\" : i32x2;")};
    CfxTree body = {Line("self.invLife = 0.0;"), Line("w_seen = 0.0;"), Line("w_acc = #i32x2(0, 0);")};
    if (!fields.empty())
        body.push_back(Line(row));
    std::map<std::string, std::string> held;
    for (const std::string& field : fields) {
        initNeeds.kids.push_back(Line("\"" + field + "\" : f32;"));
        held[field] = "0.0";
    }
    for (const Part& p : parts) {
        if (p.payload.empty())
            continue;
        std::set<std::string> set;
        for (const std::string& need : p.needs)
            if (std::none_of(p.payload.begin(), p.payload.end(),
                             [&](const std::string& f) { return FieldName(need) == f + p.suffix; }))
                initNeeds.kids.push_back(Line(need));
        for (const std::string& line : p.statements) {
            const auto field = std::find_if(p.payload.begin(), p.payload.end(), [&](const std::string& f) {
                return line.starts_with(f + p.suffix + " = ");
            });
            if (field == p.payload.end()) {
                body.push_back(Line(line));
                continue;
            }
            const std::string name = *field + p.suffix;
            body.push_back(Line("let " + name + " : f32 = " + line.substr(name.size() + 3)));
            set.insert(*field);
        }
        body.push_back(Line("let w_on" + p.suffix + " : bool = " + named(p) + ";"));
        for (const std::string& field : p.payload) {
            const std::string next = "w_h" + p.suffix + field;
            body.push_back(Line("let " + next + " : f32 = select(w_on" + p.suffix + ", " +
                                (set.contains(field) ? field + p.suffix : std::string("0.0")) + ", " + held[field] +
                                ");"));
            held[field] = next;
        }
    }
    for (const std::string& field : fields)
        body.push_back(Line(field + " = " + held[field] + ";"));
    init.kids.push_back(std::move(initNeeds));
    init.kids.insert(init.kids.end(), body.begin(), body.end());
    root.kids.push_back(std::move(init));

    CfxNode evolve = Head("evolve");
    CfxNode needs = Head("needs");
    needs.kids = {Line("\"EventStream\" : samplerEventStreamC;"), Line("\"w_seen\" : f32;"),
                  Line("\"w_acc\" : i32x2;")};
    for (const std::string& field : fields)
        needs.kids.push_back(Line("\"" + field + "\" : f32;"));
    evolve.kids = {std::move(needs), Line(row), Line("let w_a : f32 = w_seen;"),
                   Line("let w_b : f32 = effect.age();"), Line("let w_c : i32x2 = w_acc;")};
    for (const std::string& field : fields)
        evolve.kids.push_back(Line("let l" + field + " : f32 = " + field + ";"));
    // A `generate` an effect, those not named looking where no signal is.
    // Never one shared by choosing its key: the game works a page of many
    // nodes' roots at once and reads the first one's key for them all
    // (0x141D45030), so every node would start the first one's effect.
    for (std::size_t k = 0; k < parts.size(); ++k) {
        const Part& p = parts[k];
        const std::string away = "w_o" + p.suffix, generated = "w_g" + p.suffix;
        evolve.kids.push_back(Line("let " + away + " : f32 = select(" + named(p) + ", 0.0, " + std::string(kAway) + ");"));
        evolve.kids.push_back(Line("let " + generated + " : i32x3 = EventStream.generate(w_c, w_a + " + away +
                                   ", w_b + " + away + ", 0.0, scene.dt);"));
        std::string key = "w_k" + p.suffix;
        evolve.kids.push_back(Line("let " + key + " : i32 = " + event(p) + ".initPayload(" + std::to_string(k) + ", " +
                                   generated + ");"));
        for (std::size_t f = 0; f < p.payload.size(); ++f) {
            const std::string n = p.suffix + "_" + std::to_string(f);
            const std::string value = "l" + p.payload[f];
            evolve.kids.push_back(Line("let w_e" + n + " : i32 = buildPayloadElement(" + generated + ", " + value +
                                       ", " + value + ", 0);"));
            evolve.kids.push_back(Line("let w_p" + n + " : i32 = " + event(p) + ".appendPayload(" + key + ", " +
                                       std::to_string(f) + ", w_e" + n + ");"));
            key = "w_p" + n;
        }
        evolve.kids.push_back(Line(event(p) + ".kick(" + key + ");"));
    }
    for (const char* line : {"w_seen = w_b;", "let w_lr : f32 = self.lifeRatio;",
                             "let w_run : bool = effect.isRunning();", "let w_d : f32 = EventStream.duration();",
                             "self.lifeRatio = select(w_run & w_b <= w_d, w_lr, 1.0);"})
        evolve.kids.push_back(Line(line));
    root.kids.push_back(std::move(evolve));
    return root;
}

/// Adds @p from after @p to, a blank line between.
void Append(CfxTree& to, CfxTree& from) {
    while (!from.empty() && !from.back().block && from.back().text.empty())
        from.pop_back();
    if (from.empty())
        return;
    if (!to.empty())
        to.push_back({});
    to.insert(to.end(), std::make_move_iterator(from.begin()), std::make_move_iterator(from.end()));
}

} // namespace

std::optional<CornPack> PackCornEffects(const CornTables& tables, CornLane lane, const std::string& name) {
    CornPack out;
    out.packed.assign(tables.bundles.size(), false);
    std::vector<Part> parts;
    std::string frame;
    std::set<std::string> imports;
    for (u32 t = 0; t < tables.bundles.size(); ++t) {
        f32 first = std::numeric_limits<f32>::max(), last = -1.0f;
        for (const CornEffectRow& row : tables.rows)
            if (row.bundle == t && row.lane == lane) {
                first = std::min(first, row.row);
                last = std::max(last, row.row);
            }
        if (last < 0.0f)
            continue;
        const CfxBundle& bundle = tables.bundles[t];
        std::string mine;
        std::optional<Part> part = ReadPart(bundle, mine);
        if (!part || (!parts.empty() && mine != frame))
            continue;
        frame = mine;
        part->table = t;
        part->suffix = "_fx" + std::to_string(parts.size());
        part->first = first;
        part->last = last;
        Suffix(*part);
        for (const auto& [file, text] : bundle.files)
            if (file == "functions.cfx")
                for (std::size_t at = text.find("import "); at != std::string::npos; at = text.find("import ", at + 1))
                    imports.insert(text.substr(at, text.find('\n', at) - at));
        out.packed[t] = true;
        parts.push_back(std::move(*part));
    }
    if (parts.size() < 2)
        return std::nullopt;

    CfxTree code = {Root(parts, lane)}, renderers;
    CfxNode stream = Head("sampler " + std::string(kStream) + " : EventStream");
    stream.kids.push_back(Line("Times = [0];"));
    CfxTree samplers = {std::move(stream)};
    std::map<std::string, CfxNode> attributes;
    CfxNode graph = Head("graph");
    graph.kids = {Line(frame), Line("spawn &" + std::string(kRoot) + ";")};
    for (Part& p : parts) {
        graph.kids.push_back(Line("&" + std::string(kRoot) + " emits \"" + std::string(kSignal) + p.suffix + "\" -> &" +
                                  p.starts + ";"));
        for (const std::string& link : p.links)
            graph.kids.push_back(Line(link));
        for (CfxNode& attribute : p.declared)
            attributes.try_emplace(attribute.text, attribute);
        Append(code, p.code);
        Append(samplers, p.samplers);
        Append(renderers, p.renderers);
    }
    graph.kids.push_back(Line("&" + std::string(kRoot) + " emits \"" + std::string(kSignal) + "\";"));
    graph.kids.push_back(Line("entry;"));
    graph.kids.push_back(Line("entry \"Root\" fires &" + std::string(kRoot) + ".\"" + std::string(kSignal) + "\";"));

    // The row's own, where a table has not declared it.
    const std::string rowed = CornLaneAttribute(lane);
    if (std::none_of(attributes.begin(), attributes.end(),
                     [&](const auto& a) { return a.first.starts_with("\"" + rowed + "\""); })) {
        CfxNode attribute = Head("\"" + rowed + "\" : " + (CornLaneIsColour(lane) ? "f32x4" : "f32"));
        attribute.kids.push_back(Line("default = (0.0, 0, 0, 0);"));
        attributes.emplace(attribute.text, attribute);
    }
    // The first effect's `effect.cfx`, with the pack's graph and attributes.
    const CfxBundle& like = tables.bundles[parts.front().table];
    for (const auto& [file, text] : like.files) {
        if (file == "code.cfx") {
            out.bundle.files.emplace_back(file, WriteCfx(code));
        } else if (file == "samplers.cfx") {
            out.bundle.files.emplace_back(file, WriteCfx(samplers));
        } else if (file == "renderers.cfx") {
            out.bundle.files.emplace_back(file, WriteCfx(renderers));
        } else if (file == "functions.cfx") {
            std::string lines = text.substr(0, text.find("import "));
            for (const std::string& line : imports)
                lines += line + "\n";
            out.bundle.files.emplace_back(file, std::move(lines));
        } else {
            CfxTree effect = *ReadCfx(text);
            for (CfxNode& node : effect) {
                if (node.text == "graph") {
                    node = graph;
                } else if (node.text == "attributes") {
                    node.kids.clear();
                    for (const auto& [head, attribute] : attributes)
                        node.kids.push_back(attribute);
                }
            }
            out.bundle.files.emplace_back(file, WriteCfx(effect));
        }
    }
    out.bundle.name = name;
    for (const Part& p : parts) {
        const CfxBundle& bundle = tables.bundles[p.table];
        for (const CornTextureNeed& need : bundle.textures)
            if (std::none_of(out.bundle.textures.begin(), out.bundle.textures.end(),
                             [&](const CornTextureNeed& t) { return t.documentTexture == need.documentTexture; }))
                out.bundle.textures.push_back(need);
        for (const CornGeneratedTexture g : bundle.generated)
            if (std::find(out.bundle.generated.begin(), out.bundle.generated.end(), g) == out.bundle.generated.end())
                out.bundle.generated.push_back(g);
    }
    out.bundle.contentHash = ContentHash(out.bundle.files);
    return out;
}

} // namespace whiteout::flakes
