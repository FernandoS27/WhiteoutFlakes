#include "sc2_light_data.h"

#include "whiteout/flakes/content_provider.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace whiteout::flakes::io {

namespace {

constexpr usize kNpos = std::string_view::npos;

bool IsNameChar(char c) {
    return c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '/' && c != '>';
}

// One element: its name, the attribute text after the name, and its body
// (empty when self-closing). It spans [begin, end).
struct Tag {
    std::string_view name;
    std::string_view attrs;
    std::string_view body;
    usize begin = kNpos;
    usize end = kNpos;
};

// The next element at or after @p from, skipping declarations, comments and
// closing tags. None of the elements read here nests in one of its own name.
std::optional<Tag> NextTag(std::string_view s, usize from) {
    while (from < s.size()) {
        const usize lt = s.find('<', from);
        if (lt == kNpos || lt + 1 >= s.size())
            return std::nullopt;
        if (s.compare(lt, 4, "<!--") == 0) {
            const usize e = s.find("-->", lt);
            if (e == kNpos)
                return std::nullopt;
            from = e + 3;
            continue;
        }
        if (s[lt + 1] == '?' || s[lt + 1] == '/' || s[lt + 1] == '!') {
            const usize e = s.find('>', lt);
            if (e == kNpos)
                return std::nullopt;
            from = e + 1;
            continue;
        }
        usize nameEnd = lt + 1;
        while (nameEnd < s.size() && IsNameChar(s[nameEnd]))
            ++nameEnd;
        usize gt = nameEnd;
        for (bool quoted = false; gt < s.size() && (quoted || s[gt] != '>'); ++gt)
            quoted = (s[gt] == '"') ? !quoted : quoted;
        if (gt >= s.size())
            return std::nullopt;
        Tag t;
        t.begin = lt;
        t.name = s.substr(lt + 1, nameEnd - lt - 1);
        const bool selfClosing = s[gt - 1] == '/';
        t.attrs = s.substr(nameEnd, (selfClosing ? gt - 1 : gt) - nameEnd);
        if (selfClosing) {
            t.end = gt + 1;
            return t;
        }
        std::string close = "</";
        close.append(t.name);
        usize c = s.find(close, gt + 1);
        while (c != kNpos && c + close.size() < s.size() && IsNameChar(s[c + close.size()]))
            c = s.find(close, c + 1);
        if (c == kNpos) {
            t.body = s.substr(gt + 1);
            t.end = s.size();
            return t;
        }
        t.body = s.substr(gt + 1, c - gt - 1);
        const usize e = s.find('>', c);
        t.end = (e == kNpos) ? s.size() : e + 1;
        return t;
    }
    return std::nullopt;
}

template <class Fn>
void ForEachAttr(std::string_view attrs, Fn&& fn) {
    usize p = 0;
    while (p < attrs.size()) {
        const usize eq = attrs.find('=', p);
        if (eq == kNpos)
            return;
        usize k = p;
        while (k < eq && !IsNameChar(attrs[k]))
            ++k;
        usize kEnd = eq;
        while (kEnd > k && (attrs[kEnd - 1] == ' ' || attrs[kEnd - 1] == '\t'))
            --kEnd;
        const usize open = attrs.find('"', eq);
        if (open == kNpos)
            return;
        const usize close = attrs.find('"', open + 1);
        if (close == kNpos)
            return;
        fn(attrs.substr(k, kEnd - k), attrs.substr(open + 1, close - open - 1));
        p = close + 1;
    }
}

std::optional<std::string_view> Attr(std::string_view attrs, std::string_view name) {
    std::optional<std::string_view> out;
    ForEachAttr(attrs, [&](std::string_view k, std::string_view v) {
        if (!out && k == name)
            out = v;
    });
    return out;
}

// strtof, not from_chars: floating-point from_chars needs macOS 26's libc++.
f32 ToF(std::string_view v) {
    while (!v.empty() && v.front() == ' ')
        v.remove_prefix(1);
    if (v.empty())
        return 0.0f;
    return std::strtof(std::string(v).c_str(), nullptr);
}

// A field's value as written: the whole list (`value=` or an attribute), or
// some of its X/Y/Z components.
struct FieldValue {
    std::optional<std::string_view> all;
    std::optional<std::string_view> xyz[3];
};

FieldValue ElementValue(std::string_view attrs) {
    FieldValue f;
    ForEachAttr(attrs, [&](std::string_view k, std::string_view v) {
        if (k == "value")
            f.all = v;
        else if (k == "X")
            f.xyz[0] = v;
        else if (k == "Y")
            f.xyz[1] = v;
        else if (k == "Z")
            f.xyz[2] = v;
    });
    return f;
}

void SetVector(Vector3f& v, const FieldValue& f) {
    f32* comps[3] = {&v.x, &v.y, &v.z};
    if (f.all) {
        std::string_view list = *f.all;
        for (f32* c : comps) {
            if (list.empty())
                break;
            const usize comma = list.find(',');
            *c = ToF(list.substr(0, comma));
            list = (comma == kNpos) ? std::string_view{} : list.substr(comma + 1);
        }
    }
    for (usize k = 0; k < 3; ++k)
        if (f.xyz[k])
            *comps[k] = ToF(*f.xyz[k]);
}

void SetScalar(f32& out, const FieldValue& f) {
    if (f.all)
        out = ToF(*f.all);
}

void SetFlag(bool& out, const FieldValue& f) {
    if (f.all)
        out = ToF(*f.all) != 0.0f;
}

void ApplyLightField(Sc2DirectionalLight& l, std::string_view key, const FieldValue& f) {
    if (key == "Color")
        SetVector(l.color, f);
    else if (key == "ColorMultiplier")
        SetScalar(l.colorMultiplier, f);
    else if (key == "SpecularColor")
        SetVector(l.specularColor, f);
    else if (key == "SpecColorMultiplier")
        SetScalar(l.specColorMultiplier, f);
    else if (key == "Direction")
        SetVector(l.direction, f);
}

void ApplyField(Sc2LightInfo& info, std::string_view key, const FieldValue& f) {
    if (key == "AmbientColor") {
        SetVector(info.ambientColor, f);
    } else if (key == "AmbientEnvironmentMultiplier") {
        SetScalar(info.ambientEnvironmentMultiplier, f);
    } else if (key == "AmbientEnvironmentMap") {
        if (f.all)
            info.ambientEnvironmentMap = std::string(*f.all);
    } else if (key == "OperatorHDR") {
        if (f.all)
            info.operatorHdr = static_cast<u8>(ToF(*f.all));
    } else if (key == "TerrainUseBackLight") {
        SetFlag(info.terrainUseBackLight, f);
    } else if (key == "DirectionalLightShadows") {
        SetFlag(info.directionalLightShadows, f);
    } else if (key == "CorrectGamma") {
        SetFlag(info.correctGamma, f);
    }
}

Sc2DirectionalLight* LightNamed(Sc2LightInfo& info, std::string_view index) {
    if (index == "Key")
        return &info.key;
    if (index == "Fill")
        return &info.fill;
    if (index == "Back")
        return &info.back;
    return nullptr;
}

// A time-of-day entry (or <SLightInfo>, which spells the same fields): its
// attributes, then its children in order.
void ApplyEntry(Sc2LightInfo& info, std::string_view attrs, std::string_view body) {
    ForEachAttr(attrs, [&](std::string_view k, std::string_view v) {
        FieldValue f;
        f.all = v;
        ApplyField(info, k, f);
    });
    for (usize at = 0; auto tag = NextTag(body, at); at = tag->end) {
        if (tag->name == "Param") {
            const auto index = Attr(tag->attrs, "index");
            const auto value = Attr(tag->attrs, "value");
            if (index && value)
                info.params[std::string(*index)] = ToF(*value);
        } else if (tag->name == "DirectionalLight") {
            const auto index = Attr(tag->attrs, "index");
            Sc2DirectionalLight* light = index ? LightNamed(info, *index) : nullptr;
            if (!light)
                continue;
            ForEachAttr(tag->attrs, [&](std::string_view k, std::string_view v) {
                FieldValue f;
                f.all = v;
                ApplyLightField(*light, k, f);
            });
            for (usize in = 0; auto field = NextTag(tag->body, in); in = field->end)
                ApplyLightField(*light, field->name, ElementValue(field->attrs));
        } else {
            ApplyField(info, tag->name, ElementValue(tag->attrs));
        }
    }
}

} // namespace

f32 Sc2LightInfo::Param(std::string_view name, f32 fallback) const {
    const auto it = params.find(std::string(name));
    return it != params.end() ? it->second : fallback;
}

void Sc2LightCatalog::Add(std::string_view xml) {
    std::string_view catalog = xml;
    if (const auto root = NextTag(xml, 0); root && root->name == "Catalog")
        catalog = root->body;
    for (usize at = 0; auto tag = NextTag(catalog, at); at = tag->end) {
        if (tag->name == "SLightInfo") {
            base_.emplace_back(std::string(tag->attrs), std::string(tag->body));
            continue;
        }
        if (tag->name != "CLight")
            continue;
        const auto id = Attr(tag->attrs, "id");
        if (!id || id->empty())
            continue;
        Record& rec = records_[std::string(*id)];
        if (const auto parent = Attr(tag->attrs, "parent"); parent && !parent->empty())
            rec.parent = std::string(*parent);
        if (const auto def = Attr(tag->attrs, "default"); def && *def == "1") {
            rec.isDefault = true;
            defaultId_ = std::string(*id);
        }
        // An entry without index= is the definition's next one.
        i32 ordinal = 0;
        for (usize in = 0; auto child = NextTag(tag->body, in); in = child->end) {
            if (child->name == "ToDInfoArray") {
                const auto index = Attr(child->attrs, "index");
                const i32 slot = index ? static_cast<i32>(ToF(*index)) : ordinal++;
                if (slot == 0)
                    rec.entries.emplace_back(std::string(child->attrs), std::string(child->body));
            } else if (child->name == "EditorCategories") {
                const auto value = Attr(child->attrs, "value");
                if (value && value->find("LightGroup:Tilesets") != kNpos)
                    rec.tileset = true;
            } else {
                // A CLight-level field (AmbientEnvironmentMap): the element
                // itself, as a one-child body.
                rec.entries.emplace_back(std::string{},
                                         std::string(tag->body.substr(child->begin, child->end - child->begin)));
            }
        }
    }
}

void Sc2LightCatalog::ApplyChain(const std::string& id, Sc2LightInfo& info, int depth) const {
    const auto it = records_.find(id);
    if (it == records_.end() || depth > 32)
        return;
    const Record& rec = it->second;
    std::string parent = rec.parent;
    if (parent.empty() && !rec.isDefault)
        parent = defaultId_;
    if (!parent.empty() && parent != id)
        ApplyChain(parent, info, depth + 1);
    for (const auto& [attrs, body] : rec.entries)
        ApplyEntry(info, attrs, body);
}

std::optional<Sc2LightInfo> Sc2LightCatalog::Resolve(std::string_view id) const {
    const std::string key(id);
    if (records_.find(key) == records_.end())
        return std::nullopt;
    Sc2LightInfo info;
    for (const auto& [attrs, body] : base_)
        ApplyEntry(info, attrs, body);
    ApplyChain(key, info, 0);
    return info;
}

std::vector<std::string> Sc2LightCatalog::Tilesets() const {
    std::vector<std::string> ids;
    for (const auto& [id, rec] : records_)
        if (rec.tileset)
            ids.push_back(id);
    const auto lower = [](char c) { return std::tolower(static_cast<unsigned char>(c)); };
    std::sort(ids.begin(), ids.end(), [&](const std::string& a, const std::string& b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                                            [&](char x, char y) { return lower(x) < lower(y); });
    });
    return ids;
}

Sc2LightCatalog ReadSc2LightCatalog(IContentProvider& provider, bool heroes) {
    // The melee load order; the campaign and map mods relight their own
    // records and never the two the viewer reads.
    static constexpr const char* kSc2[] = {
        "mods/core.sc2mod/base.sc2data/gamedata/lightdata.xml",
        "mods/liberty.sc2mod/base.sc2data/gamedata/lightdata.xml",
        "mods/swarm.sc2mod/base.sc2data/gamedata/lightdata.xml",
        "mods/void.sc2mod/base.sc2data/gamedata/lightdata.xml",
        "mods/libertymulti.sc2mod/base.sc2data/gamedata/lightdata.xml",
        "mods/swarmmulti.sc2mod/base.sc2data/gamedata/lightdata.xml",
        "mods/voidmulti.sc2mod/base.sc2data/gamedata/lightdata.xml",
    };
    // The battleground mods only add records: their maps' own tileset lights.
    static constexpr const char* kHeroes[] = {
        "mods/core.stormmod/base.stormdata/gamedata/lightdata.xml",
        "mods/heroesdata.stormmod/base.stormdata/gamedata/lightdata.xml",
        "mods/heroesmapmods/battlegroundmapmods/braxisholdoutdata.stormmod/base.stormdata/gamedata/lightdata.xml",
        "mods/heroesmapmods/battlegroundmapmods/starcraft.stormmod/base.stormdata/gamedata/lightdata.xml",
        "mods/heroesmapmods/battlegroundmapmods/tombofthespiderqueen.stormmod/base.stormdata/gamedata/lightdata.xml",
        "mods/heroesmapmods/battlegroundmapmods/towersofdoom.stormmod/base.stormdata/gamedata/lightdata.xml",
        "mods/heroesmapmods/battlegroundmapmods/warheadjunctiondata.stormmod/base.stormdata/gamedata/lightdata.xml",
    };
    Sc2LightCatalog catalog;
    auto read = [&](const char* path) {
        const auto bytes = provider.ReadFile(std::string(path));
        if (bytes && !bytes->empty())
            catalog.Add(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
    };
    if (heroes) {
        for (const char* p : kHeroes)
            read(p);
    } else {
        for (const char* p : kSc2)
            read(p);
    }
    return catalog;
}

} // namespace whiteout::flakes::io
