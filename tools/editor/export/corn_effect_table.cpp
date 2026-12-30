#include "corn_effect_table.h"

#include "cfx_text.h"
#include "cfx_tree.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

/// The names a merged effect adds, which no writer uses.
constexpr std::string_view kRow = "w_ix";
constexpr std::string_view kColumns = "w_row";
constexpr std::string_view kTable = "w_tab";

/// The longest row of numbers one effect may take from its table: a program
/// that reads one looks up a curve every four, for each particle.
constexpr std::size_t kMaxTableColumns = 96;

/// Past this a float has no room for every whole number.
constexpr i64 kMaxTableInt = i64{1} << 23;

std::string_view FileText(const CfxBundle& bundle, std::string_view name) {
    for (const auto& [file, text] : bundle.files)
        if (file == name)
            return text;
    return {};
}

bool WordPart(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

/// @p line with each number replaced by what @p visit gives for it.
template <typename Visit>
std::string EachNumber(std::string_view line, Visit&& visit) {
    const auto digit = [&](std::size_t i) { return i < line.size() && line[i] >= '0' && line[i] <= '9'; };
    std::string out;
    std::size_t at = 0;
    while (at < line.size()) {
        const bool starts = at == 0 || (!WordPart(line[at - 1]) && line[at - 1] != '.');
        std::size_t end = at + (line[at] == '-' ? 1 : 0);
        if (!starts || !digit(end)) {
            out += line[at++];
            continue;
        }
        while (digit(end))
            ++end;
        if (end < line.size() && line[end] == '.' && digit(end + 1))
            for (++end; digit(end);)
                ++end;
        if (end < line.size() && line[end] == 'e') {
            const std::size_t sign = end + 1 < line.size() && (line[end + 1] == '-' || line[end + 1] == '+') ? 2 : 1;
            if (digit(end + sign))
                for (end += sign; digit(end);)
                    ++end;
        }
        if (end < line.size() && WordPart(line[end])) {
            out += line[at++];
            continue;
        }
        out += visit(line.substr(at, end - at));
        at = end;
    }
    return out;
}

bool IsWhole(std::string_view number) {
    return number.find_first_of(".e") == std::string_view::npos;
}

/// A number that has to stand in the text: which element of a payload, what a
/// lerp is, and a whole number a float cannot hold.
bool IsFixed(std::string_view number, std::string_view line) {
    if (!IsWhole(number))
        return false;
    i64 value = 0;
    const auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), value);
    return error != std::errc{} || value > kMaxTableInt || value < -kMaxTableInt ||
           line.find("Payload") != std::string_view::npos;
}

struct Key {
    f32 time = 0.0f;
    std::string value;
};

/// A curve sampler whose keys may differ from row to row.
struct FreeCurve {
    std::string valueType; ///< Its `ValueType` line, empty for a float's.
    std::vector<Key> keys;
};

std::optional<FreeCurve> ReadCurve(const CfxNode& sampler) {
    FreeCurve curve;
    const CfxNode* keys = nullptr;
    bool linear = false;
    for (const CfxNode& kid : sampler.kids) {
        if (kid.block && kid.text.starts_with("keys "))
            keys = &kid;
        else if (kid.text == "Interpolator = Linear;")
            linear = true;
        else if (kid.text.starts_with("ValueType = "))
            curve.valueType = kid.text;
        else
            return std::nullopt;
    }
    if (keys == nullptr || !linear || keys->kids.empty())
        return std::nullopt;
    for (const CfxNode& line : keys->kids) {
        const std::size_t equals = line.text.find(" = ");
        if (line.block || equals == std::string::npos)
            return std::nullopt;
        Key key;
        // strtof, not from_chars: floating-point from_chars needs macOS 26's libc++.
        char* end = nullptr;
        key.time = std::strtof(line.text.c_str(), &end);
        if (equals == 0 || end != line.text.c_str() + equals || !std::isfinite(key.time) || key.time < 0.0f ||
            (!curve.keys.empty() && key.time < curve.keys.back().time))
            return std::nullopt;
        key.value = line.text.substr(equals + 3);
        curve.keys.push_back(std::move(key));
    }
    return curve;
}

/// `sampler "<name>" : Curve = &<handle>;` of a layer: (name, handle).
std::vector<std::pair<std::string, std::string>> LayerCurves(const CfxNode& layer) {
    std::vector<std::pair<std::string, std::string>> out;
    const CfxNode* properties = layer.Block("properties");
    if (properties == nullptr)
        return out;
    constexpr std::string_view kHead = "sampler \"", kMiddle = "\" : Curve = &";
    for (const CfxNode& line : properties->kids) {
        const std::size_t middle = line.text.find(kMiddle);
        if (!line.text.starts_with(kHead) || middle == std::string::npos || !line.text.ends_with(';'))
            continue;
        const std::size_t handle = middle + kMiddle.size();
        out.emplace_back(line.text.substr(kHead.size(), middle - kHead.size()),
                         line.text.substr(handle, line.text.size() - 1 - handle));
    }
    return out;
}

/// Whether @p program binds the sampler @p name. One that does not may have a
/// local called the same: the `wow` writer's `w_scale` is a curve in `evolve`
/// and the node's scale in `init`.
bool BindsSampler(const CfxNode& program, const std::string& name) {
    const CfxNode* needs = program.Block("needs");
    return needs != nullptr && std::any_of(needs->kids.begin(), needs->kids.end(), [&](const CfxNode& need) {
               return need.text.starts_with("\"" + name + "\" : sampler");
           });
}

/// Every use of @p name in @p line is a `.sample(` of it.
bool OnlySampled(std::string_view line, std::string_view name) {
    for (std::size_t at = line.find(name); at != std::string_view::npos; at = line.find(name, at + 1)) {
        const std::size_t end = at + name.size();
        if ((at > 0 && WordPart(line[at - 1])) || (end < line.size() && WordPart(line[end])))
            continue;
        if (!line.substr(end).starts_with(".sample("))
            return false;
    }
    return true;
}

/// A bundle read for merging.
struct Effect {
    CfxTree code, samplers, effect;
    /// Its numbers a row may set, in the order the text has them.
    std::vector<std::string> numbers;
    /// Its curves a row may set, by handle.
    std::map<std::string, FreeCurve> curves;
    /// All the rest: two effects merge when it is the same.
    std::string shape;
};

void AddShape(std::string& shape, const CfxNode& node) {
    shape += node.text;
    shape += node.block ? "{\n" : "\n";
    for (const CfxNode& kid : node.kids)
        AddShape(shape, kid);
    if (node.block)
        shape += "}\n";
}

std::optional<Effect> ReadEffect(const CfxBundle& bundle) {
    Effect out;
    std::optional<CfxTree> code = ReadCfx(FileText(bundle, "code.cfx"));
    std::optional<CfxTree> samplers = ReadCfx(FileText(bundle, "samplers.cfx"));
    std::optional<CfxTree> effect = ReadCfx(FileText(bundle, "effect.cfx"));
    if (!code || !samplers || !effect || code->empty() || CfxBlock(*effect, "attributes") == nullptr)
        return std::nullopt;
    out.code = std::move(*code);
    out.samplers = std::move(*samplers);
    out.effect = std::move(*effect);
    for (const auto& [file, text] : bundle.files)
        for (const std::string_view mine : {kRow, kColumns, kTable})
            if (text.find(mine) != std::string::npos)
                return std::nullopt;

    // The curves that are only ever sampled, so a row can shift the time.
    std::map<std::string, bool> sampled;
    for (CfxNode& layer : out.code)
        for (const auto& [name, handle] : LayerCurves(layer)) {
            bool only = true;
            ForEachCfxStatement(layer, [&](CfxNode& program, CfxNode& line) {
                only = only && (!BindsSampler(program, name) || OnlySampled(line.text, name));
            });
            const auto [at, added] = sampled.emplace(handle, only);
            at->second = at->second && only;
        }
    for (const CfxNode& node : out.samplers) {
        const std::string handle = CfxHeadName(node.text, "sampler");
        const auto found = sampled.find(handle);
        if (node.block && node.text.ends_with(" : Curve") && found != sampled.end() && found->second)
            if (std::optional<FreeCurve> curve = ReadCurve(node)) {
                out.shape += node.text + " " + curve->valueType + "\n";
                out.curves.emplace(handle, std::move(*curve));
                continue;
            }
        AddShape(out.shape, node);
    }

    CfxTree shaped = out.code;
    for (CfxNode& layer : shaped)
        ForEachCfxStatement(layer, [&](CfxNode&, CfxNode& line) {
            line.text = EachNumber(line.text, [&](std::string_view number) -> std::string {
                if (IsFixed(number, line.text))
                    return std::string(number);
                out.numbers.emplace_back(number);
                return IsWhole(number) ? "#i" : "#f";
            });
        });
    for (const CfxNode& node : shaped)
        AddShape(out.shape, node);

    // The attributes but for their defaults: a node sends every one it declares.
    for (const CfxNode& node : out.effect) {
        if (node.text != "attributes") {
            AddShape(out.shape, node);
            continue;
        }
        for (const CfxNode& attribute : node.kids)
            out.shape += attribute.text + "\n";
    }
    for (const auto& [file, text] : bundle.files)
        if (file != "code.cfx" && file != "samplers.cfx" && file != "effect.cfx")
            out.shape += file + "\n" + text;
    for (const CornTextureNeed& texture : bundle.textures)
        out.shape += "t" + std::to_string(texture.documentTexture);
    for (const CornGeneratedTexture texture : bundle.generated)
        out.shape += "g" + std::to_string(static_cast<u32>(texture));
    return out;
}

/// A curve's rows laid end to end: row `i` is read at `i * stride + t`, `t`
/// held to `[0, length]`.
struct LaidCurve {
    CfxNode sampler;
    f32 stride = 0.0f;
    f32 length = 0.0f;
};

LaidCurve LayCurve(const CfxNode& sampler, const std::vector<const FreeCurve*>& rows) {
    LaidCurve out;
    for (const FreeCurve* row : rows)
        out.length = std::max(out.length, row->keys.back().time);
    out.stride = std::floor(out.length) + 1.0f;

    CfxNode keys;
    keys.block = true;
    f32 last = -1.0f;
    const auto add = [&](f32 time, const std::string& value) {
        // A step is two keys one unit of precision apart, which the shift may
        // round to one: a step still has to go up.
        if (time <= last)
            time = std::nextafter(last, std::numeric_limits<f32>::max());
        last = time;
        keys.kids.push_back({CfxFloat(time) + " = " + value, false, {}});
    };
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const f32 start = static_cast<f32>(i) * out.stride;
        const std::vector<Key>& row = rows[i]->keys;
        if (row.front().time > 0.0f)
            add(start, row.front().value);
        for (const Key& key : row)
            add(start + key.time, key.value);
        if (row.back().time < out.length)
            add(start + out.length, row.back().value);
    }
    keys.text = "keys " + std::to_string(keys.kids.size());

    out.sampler.block = true;
    out.sampler.text = sampler.text;
    for (const CfxNode& kid : sampler.kids)
        out.sampler.kids.push_back(kid.block ? keys : kid);
    return out;
}

/// @p text with the time of every `<name>.sample(...)` of a laid curve moved to
/// its row's.
std::string ShiftSamples(std::string_view text, const std::map<std::string, const LaidCurve*>& laid) {
    constexpr std::string_view kCall = ".sample(";
    std::string out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t call = text.find(kCall, at);
        if (call == std::string_view::npos)
            break;
        std::size_t start = call;
        while (start > at && WordPart(text[start - 1]))
            --start;
        const std::size_t open = call + kCall.size();
        const auto found = laid.find(std::string(text.substr(start, call - start)));
        out += text.substr(at, open - at);
        at = open;
        if (found == laid.end())
            continue;
        std::size_t end = open;
        for (u32 depth = 1; end < text.size(); ++end) {
            depth += text[end] == '(' ? 1 : 0;
            depth -= text[end] == ')' ? 1 : 0;
            if (depth == 0)
                break;
        }
        const LaidCurve& curve = *found->second;
        out += std::string(kRow) + " * " + CfxFloat(curve.stride) + " + clamp(" +
               ShiftSamples(text.substr(open, end - open), laid) + ", 0.0, " + CfxFloat(curve.length) + ")";
        at = end;
    }
    out += text.substr(at);
    return out;
}

/// The attribute @p lane is carried by, as an effect declares it.
CfxNode LaneAttribute(CornLane lane) {
    CfxNode out;
    out.block = true;
    out.text = "\"" + CornLaneAttribute(lane) + "\" : " + (CornLaneIsColour(lane) ? "f32x4" : "f32");
    out.kids.push_back({"default = (0.0, 0, 0, 0);", false, {}});
    return out;
}

/// The `properties` of @p layer, made after its `using` when it has none.
CfxNode& PropertiesOf(CfxNode& layer) {
    if (CfxNode* found = layer.Block("properties"))
        return *found;
    CfxNode made;
    made.block = true;
    made.text = "properties";
    const auto after = std::find_if(layer.kids.begin(), layer.kids.end(),
                                    [](const CfxNode& kid) { return !kid.text.starts_with("using "); });
    return *layer.kids.insert(after, std::move(made));
}

/// @p effects as one effect whose first row is @p first; nothing when its table
/// would be past its size.
std::optional<CfxBundle> Merge(std::span<const CfxBundle> bundles, const std::vector<const Effect*>& effects,
                               const std::vector<u32>& members, CornLane lane, u32 first) {
    // The columns: what varies, alike ones once. Per number of the text, its column.
    std::vector<std::vector<std::string>> columns;
    std::map<std::size_t, std::size_t> columnOf;
    std::map<std::vector<std::string>, std::size_t> known;
    const std::size_t numbers = effects.front()->numbers.size();
    for (std::size_t n = 0; n < numbers; ++n) {
        std::vector<std::string> column;
        for (const Effect* effect : effects)
            column.push_back(effect->numbers[n]);
        if (std::all_of(column.begin(), column.end(), [&](const std::string& v) { return v == column.front(); }))
            continue;
        const auto [at, added] = known.emplace(column, columns.size());
        if (added)
            columns.push_back(std::move(column));
        columnOf[n] = at->second;
    }
    if (columns.size() > kMaxTableColumns)
        return std::nullopt;

    // The curves that vary, laid end to end.
    std::map<std::string, LaidCurve> laid;
    CfxTree samplers = effects.front()->samplers;
    for (CfxNode& sampler : samplers) {
        const std::string handle = CfxHeadName(sampler.text, "sampler");
        const auto mine = effects.front()->curves.find(handle);
        if (mine == effects.front()->curves.end())
            continue;
        std::vector<const FreeCurve*> rows;
        bool varies = false;
        for (const Effect* effect : effects) {
            rows.push_back(&effect->curves.at(handle));
            const auto same = [](const Key& a, const Key& b) { return a.time == b.time && a.value == b.value; };
            varies = varies || !std::equal(rows.front()->keys.begin(), rows.front()->keys.end(),
                                           rows.back()->keys.begin(), rows.back()->keys.end(), same);
        }
        if (!varies)
            continue;
        LaidCurve curve = LayCurve(sampler, rows);
        sampler = curve.sampler;
        laid.emplace(handle, std::move(curve));
    }

    // The programs read their row.
    const std::string attribute = CornLaneAttribute(lane);
    const std::string bind = "attrib \"__a_" + attribute + "\";";
    CfxTree code = effects.front()->code;
    std::size_t number = 0;
    for (CfxNode& layer : code) {
        std::map<std::string, const LaidCurve*> curves;
        for (const auto& [name, handle] : LayerCurves(layer))
            if (const auto found = laid.find(handle); found != laid.end())
                curves[name] = &found->second;

        std::set<std::size_t> layerTables;
        bool layerReads = false;
        for (CfxNode& program : layer.kids) {
            if (!program.block || (program.text != "init" && program.text != "evolve"))
                continue;
            std::set<std::size_t> tables;
            bool reads = false;
            CfxNode only;
            only.kids.push_back(std::move(program));
            ForEachCfxStatement(only, [&](CfxNode&, CfxNode& line) {
                std::string text = EachNumber(line.text, [&](std::string_view value) -> std::string {
                    if (IsFixed(value, line.text))
                        return std::string(value);
                    const auto column = columnOf.find(number++);
                    if (column == columnOf.end())
                        return std::string(value);
                    const std::size_t table = column->second / 4;
                    tables.insert(table);
                    const std::string read =
                        std::string(kColumns) + std::to_string(table) + "." + "xyzw"[column->second % 4];
                    return IsWhole(value) ? "(floor(" + read + " + 0.5) as i32)" : read;
                });
                if (!curves.empty())
                    text = ShiftSamples(text, curves);
                reads = reads || CfxNames(text, kRow);
                line.text = std::move(text);
            });
            program = std::move(only.kids.front());
            if (tables.empty() && !reads)
                continue;

            CfxNode* needs = program.Block("needs");
            if (needs == nullptr && !tables.empty()) {
                CfxNode made;
                made.block = true;
                made.text = "needs";
                needs = &*program.kids.insert(program.kids.begin(), std::move(made));
            }
            CfxTree lets;
            lets.push_back({"let " + std::string(kRow) + " : f32 = floor(" + CornLaneRead(lane) + " + 0.5)" +
                                (first != 0 ? " - " + CfxFloat(static_cast<f32>(first)) : std::string()) + ";",
                            false,
                            {}});
            for (const std::size_t table : tables) {
                const std::string name = std::string(kTable) + std::to_string(table);
                needs->kids.push_back({"\"" + name + "\" : samplerCurve4C;", false, {}});
                lets.push_back({"let " + std::string(kColumns) + std::to_string(table) + " : f32x4 = " + name +
                                    ".sample(" + std::string(kRow) + ");",
                                false,
                                {}});
            }
            program.kids.insert(program.kids.begin() + (needs != nullptr ? 1 : 0), lets.begin(), lets.end());
            layerTables.insert(tables.begin(), tables.end());
            layerReads = true;
        }
        if (!layerReads)
            continue;
        CfxNode& properties = PropertiesOf(layer);
        if (std::none_of(properties.kids.begin(), properties.kids.end(),
                         [&](const CfxNode& kid) { return kid.text == bind; }))
            properties.kids.push_back({bind, false, {}});
        for (const std::size_t table : layerTables) {
            const std::string name = std::string(kTable) + std::to_string(table);
            properties.kids.push_back({"sampler \"" + name + "\" : Curve = &" + name + "Curve;", false, {}});
        }
    }

    // The table: a key a row, four columns a curve.
    for (std::size_t t = 0; t * 4 < columns.size(); ++t) {
        CfxNode curve, keys;
        curve.block = keys.block = true;
        curve.text = "sampler " + std::string(kTable) + std::to_string(t) + "Curve : Curve";
        curve.kids.push_back({"ValueType = 4;", false, {}});
        curve.kids.push_back({"Interpolator = Linear;", false, {}});
        keys.text = "keys " + std::to_string(effects.size());
        for (std::size_t row = 0; row < effects.size(); ++row) {
            std::string line = CfxFloat(static_cast<f32>(row)) + " = (";
            for (std::size_t c = 0; c < 4; ++c) {
                const std::size_t column = t * 4 + c;
                std::string value = column < columns.size() ? columns[column][row] : "0.0";
                if (IsWhole(value))
                    value += ".0";
                line += (c != 0 ? ", " : "") + value;
            }
            keys.kids.push_back({line + ")", false, {}});
        }
        curve.kids.push_back(std::move(keys));
        samplers.push_back({});
        samplers.push_back(std::move(curve));
    }

    CfxTree effect = effects.front()->effect;
    CfxNode& attributes = *CfxBlock(effect, "attributes");
    attributes.kids.insert(attributes.kids.begin(), LaneAttribute(lane));

    CfxBundle out = bundles[members.front()];
    for (auto& [file, text] : out.files) {
        if (file == "code.cfx")
            text = WriteCfx(code);
        else if (file == "samplers.cfx")
            text = WriteCfx(samplers);
        else if (file == "effect.cfx")
            text = WriteCfx(effect);
    }
    out.contentHash = ContentHash(out.files);
    return out;
}

} // namespace

bool CornLaneIsFree(const CfxBundle& bundle, CornLane lane) {
    return lane != CornLane::Count &&
           FileText(bundle, "effect.cfx").find("\"" + CornLaneAttribute(lane) + "\"") == std::string_view::npos;
}

CornLane PickCornRowLane(std::span<const CfxBundle> bundles) {
    CornLane best = CornLane::Count;
    std::size_t most = 0;
    for (const CornLane lane : {CornLane::Speed, CornLane::EmissionRate, CornLane::Lifespan, CornLane::ColorX}) {
        const std::size_t free = static_cast<std::size_t>(
            std::count_if(bundles.begin(), bundles.end(), [&](const CfxBundle& b) { return CornLaneIsFree(b, lane); }));
        if (free > most) {
            most = free;
            best = lane;
        }
    }
    return best;
}

CornTables TableCornEffects(std::span<const CfxBundle> bundles, CornLane lane, const std::vector<bool>& alone) {
    CornTables out;
    out.rows.resize(bundles.size());
    std::vector<std::optional<Effect>> effects(bundles.size());
    std::map<std::string, std::vector<u32>> groups;
    std::vector<const std::string*> order;
    for (u32 b = 0; b < bundles.size(); ++b) {
        const bool rowed = !(b < alone.size() && alone[b]) && CornLaneIsFree(bundles[b], lane);
        if (rowed)
            effects[b] = ReadEffect(bundles[b]);
        // A bundle by itself has a group no shape can be equal to.
        const auto [group, added] =
            groups.try_emplace(effects[b] ? effects[b]->shape : "\n" + std::to_string(b));
        if (added)
            order.push_back(&group->first);
        group->second.push_back(b);
    }

    u32 row = 0;
    const auto put = [&](CfxBundle bundle, const std::vector<u32>& members) {
        const u32 at = static_cast<u32>(out.bundles.size());
        out.bundles.push_back(std::move(bundle));
        for (const u32 b : members) {
            out.rows[b].bundle = at;
            if (effects[b])
                out.rows[b] = {at, lane, static_cast<f32>(row++)};
        }
    };
    for (const std::string* shape : order) {
        const std::vector<u32>& members = groups[*shape];
        if (members.size() > 1) {
            std::vector<const Effect*> read;
            for (const u32 b : members)
                read.push_back(&*effects[b]);
            if (std::optional<CfxBundle> merged = Merge(bundles, read, members, lane, row)) {
                put(std::move(*merged), members);
                continue;
            }
        }
        for (const u32 b : members)
            put(bundles[b], {b});
    }
    return out;
}

} // namespace whiteout::flakes
