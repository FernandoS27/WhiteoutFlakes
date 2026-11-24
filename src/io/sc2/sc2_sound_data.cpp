#include "io/sc2/sc2_sound_data.h"

#include "io/sc2/gamedata_xml.h"

#include <algorithm>
#include <cstdlib>

namespace whiteout::flakes::io {

namespace {

using namespace gamedata;

// strtof, not from_chars: floating-point from_chars needs macOS 26's libc++.
f32 ToF(std::string_view v) {
    return v.empty() ? 0.0f : std::strtof(std::string(v).c_str(), nullptr);
}

// A `min,max` range's middle.
f32 Middle(std::string_view range) {
    const usize comma = range.find(',');
    if (comma == kNpos)
        return ToF(range);
    return 0.5f * (ToF(range.substr(0, comma)) + ToF(range.substr(comma + 1)));
}

bool IsCoreMod(std::string_view path) {
    return path.starts_with("mods/core.sc2mod/") || path.starts_with("mods/core.stormmod/");
}

} // namespace

Sc2SoundCatalog::Definition Sc2SoundCatalog::Parse(std::string_view body) {
    Definition def;
    u32 ordinal = 0;
    for (usize at = 0; auto tag = NextTag(body, at); at = tag->end) {
        if (tag->name == "Volume") {
            if (const auto v = Attr(tag->attrs, "value"))
                def.volumeDb = Middle(*v);
            continue;
        }
        if (tag->name != "AssetArray")
            continue;
        AssetOp op;
        const auto index = Attr(tag->attrs, "index");
        op.slot = index ? static_cast<u32>(ToF(*index)) : ordinal++;
        if (const auto removed = Attr(tag->attrs, "removed"); removed && *removed == "1") {
            op.removed = true;
            def.assets.push_back(std::move(op));
            continue;
        }
        if (const auto file = Attr(tag->attrs, "File"))
            op.path = std::string(*file);
        if (const auto volume = Attr(tag->attrs, "Volume"))
            op.volumeDb = Middle(*volume);
        // The long form: each field an element of its own.
        for (usize in = 0; auto field = NextTag(tag->body, in); in = field->end) {
            const auto v = Attr(field->attrs, "value");
            if (!v)
                continue;
            if (field->name == "File")
                op.path = std::string(*v);
            else if (field->name == "Volume")
                op.volumeDb = Middle(*v);
        }
        def.assets.push_back(std::move(op));
    }
    return def;
}

void Sc2SoundCatalog::Add(std::string_view xml) {
    std::string_view catalog = xml;
    if (const auto root = NextTag(xml, 0); root && root->name == "Catalog")
        catalog = root->body;
    for (usize at = 0; auto tag = NextTag(catalog, at); at = tag->end) {
        if (tag->name != "CSound")
            continue;
        const auto id = Attr(tag->attrs, "id");
        if (!id || id->empty()) {
            if (const auto def = Attr(tag->attrs, "default"); def && *def == "1")
                classDefault_.push_back(Parse(tag->body));
            continue;
        }
        Record& rec = records_[std::string(*id)];
        if (const auto parent = Attr(tag->attrs, "parent"); parent && !parent->empty())
            rec.parent = std::string(*parent);
        rec.definitions.push_back(Parse(tag->body));
    }
}

void Sc2SoundCatalog::Apply(const Definition& def, std::vector<std::optional<Sc2SoundFile>>& slots,
                            f32& volumeDb) {
    if (def.volumeDb)
        volumeDb = *def.volumeDb;
    for (const AssetOp& op : def.assets) {
        if (op.slot >= 4096)
            continue;
        if (slots.size() <= op.slot)
            slots.resize(op.slot + 1);
        std::optional<Sc2SoundFile>& slot = slots[op.slot];
        if (op.removed) {
            slot.reset();
            continue;
        }
        Sc2SoundFile& entry = slot ? *slot : slot.emplace();
        if (op.path)
            entry.path = *op.path;
        if (op.volumeDb)
            entry.volumeDb = *op.volumeDb;
    }
}

void Sc2SoundCatalog::ApplyChain(const std::string& id, std::vector<std::optional<Sc2SoundFile>>& slots,
                                 f32& volumeDb, int depth) const {
    const auto it = records_.find(id);
    if (it == records_.end() || depth > 32)
        return;
    if (!it->second.parent.empty() && it->second.parent != id)
        ApplyChain(it->second.parent, slots, volumeDb, depth + 1);
    for (const Definition& def : it->second.definitions)
        Apply(def, slots, volumeDb);
}

std::optional<Sc2SoundInfo> Sc2SoundCatalog::Resolve(std::string_view id) const {
    const std::string key(id);
    if (records_.find(key) == records_.end())
        return std::nullopt;
    std::vector<std::optional<Sc2SoundFile>> slots;
    Sc2SoundInfo info;
    for (const Definition& def : classDefault_)
        Apply(def, slots, info.volumeDb);
    ApplyChain(key, slots, info.volumeDb, 0);
    for (auto& slot : slots) {
        if (!slot || slot->path.empty())
            continue;
        for (usize at = slot->path.find("##id##"); at != std::string::npos;
             at = slot->path.find("##id##", at + key.size()))
            slot->path.replace(at, 6, key);
        // Another template's token (`##Line##`, `^TemplateParam1^`) names no file.
        if (slot->path.find("##") != std::string::npos || slot->path.find('^') != std::string::npos)
            continue;
        info.files.push_back(std::move(*slot));
    }
    if (info.files.empty())
        return std::nullopt;
    return info;
}

std::vector<std::string> Sc2GameDataCatalogs(const std::vector<std::string>& listing, bool heroes,
                                             std::string_view file) {
    const std::string_view data = heroes ? ".stormdata/gamedata/" : ".sc2data/gamedata/";
    const std::string_view map = heroes ? ".stormmap/" : ".sc2map/";
    std::string suffix = "/";
    suffix.append(file);
    std::vector<std::string> out;
    for (const std::string& path : listing)
        if (path.ends_with(suffix) && path.find(data) != std::string::npos && path.find(map) == std::string::npos)
            out.push_back(path);
    const auto rank = [](const std::string& p) { return IsCoreMod(p) ? 0 : p.starts_with("mods/") ? 1 : 2; };
    std::sort(out.begin(), out.end(), [&](const std::string& a, const std::string& b) {
        const int ra = rank(a), rb = rank(b);
        return ra != rb ? ra < rb : a < b;
    });
    return out;
}

} // namespace whiteout::flakes::io
