#include "edit/handle_table.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace whiteout::flakes::edit {

namespace {

char Fold(char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

std::string FileNameOf(const std::string& path) {
    const usize slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

const char* NamelessPrefix(HandleKind kind) {
    switch (kind) {
    case HandleKind::Node:
        return "Node";
    case HandleKind::Mesh:
        return "Mesh";
    case HandleKind::Material:
        return "Material";
    case HandleKind::Texture:
        return "Texture";
    case HandleKind::Clip:
        return "Clip";
    default:
        return "Item";
    }
}

/// How far apart two handles read, for "did you mean": edits, case-blind.
usize Distance(std::string_view a, std::string_view b) {
    std::vector<usize> row(b.size() + 1);
    for (usize j = 0; j <= b.size(); ++j)
        row[j] = j;
    for (usize i = 1; i <= a.size(); ++i) {
        usize diagonal = row[0];
        row[0] = i;
        for (usize j = 1; j <= b.size(); ++j) {
            const usize up = row[j];
            row[j] = (std::min)({row[j] + 1, row[j - 1] + 1, diagonal + (Fold(a[i - 1]) == Fold(b[j - 1]) ? 0 : 1)});
            diagonal = up;
        }
    }
    return row[b.size()];
}

} // namespace

const char* HandleKindName(HandleKind kind) {
    switch (kind) {
    case HandleKind::Node:
        return "node";
    case HandleKind::Mesh:
        return "mesh";
    case HandleKind::Material:
        return "material";
    case HandleKind::Texture:
        return "texture";
    case HandleKind::Clip:
        return "clip";
    default:
        return "item";
    }
}

std::vector<std::string> MintHandles(std::span<const std::string> names, std::string_view nameless) {
    std::unordered_map<std::string, u32> total;
    for (const std::string& name : names)
        if (!name.empty())
            ++total[name];
    std::unordered_map<std::string, u32> seen;
    std::vector<std::string> handles;
    handles.reserve(names.size());
    for (usize i = 0; i < names.size(); ++i) {
        const std::string& name = names[i];
        if (name.empty())
            handles.push_back(std::string(nameless) + std::to_string(i));
        else if (total[name] == 1)
            handles.push_back(name);
        else
            handles.push_back(name + "#" + std::to_string(++seen[name]));
    }
    return handles;
}

std::vector<std::string> NamesOf(const wem::Document& document, u32 model, HandleKind kind) {
    std::vector<std::string> names;
    if (kind == HandleKind::Texture) {
        for (const wem::TextureRef& texture : document.textures)
            names.push_back(FileNameOf(texture.path));
        return names;
    }
    if (kind == HandleKind::Clip) {
        for (const wem::Clip& clip : document.clips)
            names.push_back(clip.name);
        return names;
    }
    if (model >= document.models.size())
        return names;
    const wem::Model& m = document.models[model];
    switch (kind) {
    case HandleKind::Node:
        for (const wem::Node& node : m.nodes.nodes)
            names.push_back(node.name);
        break;
    case HandleKind::Mesh:
        for (const wem::Mesh& mesh : m.meshes)
            names.push_back(mesh.name);
        break;
    case HandleKind::Material:
        names = m.materialSlots;
        break;
    default:
        break;
    }
    return names;
}

std::vector<std::string> HandlesOf(const wem::Document& document, u32 model, HandleKind kind) {
    const std::vector<std::string> names = NamesOf(document, model, kind);
    return MintHandles(names, NamelessPrefix(kind));
}

bool GlobMatch(std::string_view pattern, std::string_view text) {
    usize p = 0;
    usize t = 0;
    usize star = std::string_view::npos;
    usize resume = 0;
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || Fold(pattern[p]) == Fold(text[t]))) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            resume = t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++resume;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*')
        ++p;
    return p == pattern.size();
}

// ---- HandleTable ---------------------------------------------------------------

const std::string& HandleTable::HandleOf(HandleKind kind, u32 index) const {
    static const std::string kNone;
    const std::vector<std::string>& list = Of(kind);
    return index < list.size() ? list[index] : kNone;
}

HandleTable::Lookup HandleTable::Resolve(HandleKind kind, std::string_view handle) const {
    const std::vector<std::string>& list = Of(kind);
    const Kind& k = kinds_[static_cast<usize>(kind)];
    Lookup out;
    std::string current(handle);
    // An alias follows to the handle its object answers to now.
    for (usize hops = 0; hops < 8; ++hops) {
        const auto alias = std::find_if(k.aliases.begin(), k.aliases.end(),
                                        [&](const auto& a) { return a.first == current; });
        const auto live = std::find(list.begin(), list.end(), current);
        if (live != list.end()) {
            out.index = static_cast<u32>(live - list.begin());
            return out;
        }
        if (alias == k.aliases.end())
            break;
        current = alias->second;
    }
    for (const Removed& gone : k.removed)
        if (gone.handle == current) {
            out.error = std::string(HandleKindName(kind)) + " '" + std::string(handle) + "' was removed by " +
                        gone.by + ".";
            return out;
        }
    // The nearest names, so the next call can be right.
    std::vector<std::pair<usize, const std::string*>> near;
    for (const std::string& h : list)
        near.emplace_back(Distance(handle, h), &h);
    std::sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::string list5;
    for (usize i = 0; i < near.size() && i < 5; ++i)
        list5 += (i ? ", " : "") + *near[i].second;
    out.error = "No " + std::string(HandleKindName(kind)) + " is called '" + std::string(handle) + "'.";
    out.error += list.empty() ? " The document has none." : " Nearest: " + list5 + ". scene_query lists them all.";
    return out;
}

bool HandleTable::InUse(const Kind& kind, HandleKind which, std::string_view handle) const {
    const std::vector<std::string>& list = Of(which);
    if (std::find(list.begin(), list.end(), handle) != list.end())
        return true;
    return std::any_of(kind.aliases.begin(), kind.aliases.end(), [&](const auto& a) { return a.first == handle; });
}

std::string HandleTable::Mint(HandleKind which, const std::string& name, u32 index) {
    Kind& kind = kinds_[static_cast<usize>(which)];
    const std::string base = name.empty() ? std::string(NamelessPrefix(which)) + std::to_string(index) : name;
    // A handle an earlier removal freed comes back to the object of that name:
    // what an undone removal restores.
    const auto freed = std::find_if(kind.removed.begin(), kind.removed.end(),
                                    [&](const Removed& r) { return r.name == name && !InUse(kind, which, r.handle); });
    if (freed != kind.removed.end()) {
        std::string handle = freed->handle;
        kind.removed.erase(freed);
        return handle;
    }
    if (!InUse(kind, which, base))
        return base;
    for (u32 k = 1;; ++k)
        if (std::string candidate = base + "#" + std::to_string(k); !InUse(kind, which, candidate))
            return candidate;
}

void HandleTable::Remap(HandleKind which, const std::vector<u32>& remap, std::string_view by) {
    if (!primed_)
        return;
    std::vector<std::string>& list = handles_[static_cast<usize>(which)];
    Kind& kind = kinds_[static_cast<usize>(which)];
    // An undo's inverse remap is as long as the numbering it restores; only
    // the first entries name objects the table holds.
    if (remap.size() < list.size()) {
        // Out of step with the document: start this kind again at the next Sync.
        list.clear();
        kind.names.clear();
        return;
    }
    usize size = 0;
    for (usize from = 0; from < list.size(); ++from)
        if (remap[from] != wem::kInvalidIndex)
            size = (std::max)(size, static_cast<usize>(remap[from]) + 1);
    std::vector<std::string> handles(size);
    std::vector<std::string> names(size);
    for (usize from = 0; from < list.size(); ++from) {
        if (remap[from] == wem::kInvalidIndex) {
            if (!list[from].empty())
                kind.removed.push_back({list[from], kind.names[from], std::string(by)});
            continue;
        }
        handles[remap[from]] = std::move(list[from]);
        names[remap[from]] = std::move(kind.names[from]);
    }
    list = std::move(handles);
    kind.names = std::move(names);
}

void HandleTable::FollowMoved(HandleKind which, const std::vector<std::string>& names, std::string_view by) {
    const std::vector<std::string>& old = kinds_[static_cast<usize>(which)].names;
    const auto stands = [&](usize i) { return i < names.size() && names[i] == old[i]; };
    usize first = 0;
    while (first < old.size() && stands(first))
        ++first;
    if (first == old.size())
        return;
    // Name -> its one index, or `kInvalidIndex` where several have it.
    const auto places = [](const std::vector<std::string>& list) {
        std::unordered_map<std::string_view, u32> out;
        for (u32 i = 0; i < list.size(); ++i)
            if (!list[i].empty())
                if (const auto [at, fresh] = out.emplace(list[i], i); !fresh)
                    at->second = wem::kInvalidIndex;
        return out;
    };
    const std::unordered_map<std::string_view, u32> was = places(old);
    const std::unordered_map<std::string_view, u32> now = places(names);
    std::vector<u32> remap(old.size(), wem::kInvalidIndex);
    std::vector<u8> taken(names.size(), 0);
    bool moved = false;
    for (u32 i = 0; i < old.size(); ++i) {
        if (stands(i)) {
            remap[i] = i;
        } else if (const auto at = now.find(old[i]); at != now.end() && at->second != wem::kInvalidIndex &&
                                                     was.at(old[i]) == i) {
            remap[i] = at->second;
            moved = true;
        } else {
            continue;
        }
        taken[remap[i]] = 1;
    }
    if (!moved)
        return;
    // One whose place nothing took was renamed there; the rest are gone.
    for (u32 i = 0; i < old.size(); ++i)
        if (remap[i] == wem::kInvalidIndex && i < names.size() && !taken[i])
            remap[i] = i;
    Remap(which, remap, by);
}

void HandleTable::Sync(const wem::Document& document, u32 model, std::string_view by) {
    for (usize k = 0; k < static_cast<usize>(HandleKind::Count); ++k) {
        const HandleKind which = static_cast<HandleKind>(k);
        const std::vector<std::string> names = NamesOf(document, model, which);
        std::vector<std::string>& list = handles_[k];
        Kind& kind = kinds_[k];
        if (!primed_ || (list.empty() && !names.empty() && kind.names.empty())) {
            list = MintHandles(names, NamelessPrefix(which));
            kind.names = names;
            continue;
        }
        FollowMoved(which, names, by);
        // A shorter list: the tail went (an undone add, a merge's undo).
        while (list.size() > names.size()) {
            kind.removed.push_back({list.back(), kind.names.back(), std::string(by)});
            list.pop_back();
            kind.names.pop_back();
        }
        list.resize(names.size());
        kind.names.resize(names.size());
        for (u32 i = 0; i < names.size(); ++i) {
            if (list[i].empty()) {
                list[i] = Mint(which, names[i], i);
                kind.names[i] = names[i];
                continue;
            }
            if (kind.names[i] == names[i])
                continue;
            // Renamed: the new name's handle, and the old one still finds it.
            const std::string old = list[i];
            list[i].clear();
            list[i] = Mint(which, names[i], i);
            kind.names[i] = names[i];
            if (old != list[i])
                kind.aliases.emplace_back(old, list[i]);
        }
    }
    primed_ = true;
}

void HandleTable::Clear() {
    for (std::vector<std::string>& list : handles_)
        list.clear();
    for (Kind& kind : kinds_)
        kind = {};
    primed_ = false;
}

} // namespace whiteout::flakes::edit
