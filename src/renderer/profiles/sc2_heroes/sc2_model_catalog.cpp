#include "renderer/profiles/sc2_heroes/sc2_model_catalog.h"

#include "io/file_content_provider.h"
#include "io/m3/m3_model_adapter.h"
#include "io/progress.h"
#include "io/read_files.h"
#include "io/storage/storage_paths.h"
#include "renderer/profiles/sc2_heroes/sc2_event_data.h"
#include "whiteout/flakes/content_provider.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

namespace {

// ---------------------------------------------------------------------------
// A tag scanner, not an XML parser
// ---------------------------------------------------------------------------
//
// The catalog is machine-generated and rigidly regular: four element names, all
// attributes double-quoted, no entities in the values that matter (they are file
// paths), no CDATA. Pulling in an XML library to read `<Model value="x"/>` would
// be a dependency for a `find`, so this reads it the way the rest of src/io
// reads `.slk` and `CoreTOC` — narrowly, and only what it needs.

bool IsNameEnd(char c) {
    return c == '>' || c == '/' || std::isspace(static_cast<unsigned char>(c)) != 0;
}

/// Offset of the `>` closing the tag that starts at @p at, skipping any inside
/// a quoted attribute value. No shipped path carries one, but a `.stormmod` is
/// user content, and a tag that ends in the wrong place silently swallows the
/// next entry rather than failing.
usize FindTagEnd(std::string_view s, usize at) {
    bool quoted = false;
    for (usize i = at; i < s.size(); ++i) {
        if (s[i] == '"')
            quoted = !quoted;
        else if (s[i] == '>' && !quoted)
            return i;
    }
    return std::string_view::npos;
}

/// Offset of the next `<`+@p name element start at or after @p from, requiring
/// the name to end on a delimiter so `<Model` does not match `<ModelFoo` (and
/// so the leading `<` keeps `<LowQualityModel` from matching `Model`).
usize FindElement(std::string_view s, std::string_view name, usize from) {
    while (from < s.size()) {
        const usize at = s.find(name, from);
        if (at == std::string_view::npos || at == 0)
            return std::string_view::npos;
        const usize end = at + name.size();
        if (s[at - 1] == '<' && end < s.size() && IsNameEnd(s[end]))
            return at - 1;
        from = at + 1;
    }
    return std::string_view::npos;
}

/// The value of attribute @p name inside the single tag @p tag, or nullopt.
/// Case-insensitive on the name, because the shipped catalog spells the same
/// idea `value` on RequiredAnims and `FilePath` on RequiredAnimsEx and there is
/// no promise the casing is stable.
std::optional<std::string_view> Attr(std::string_view tag, std::string_view name) {
    auto equalsFold = [](std::string_view a, std::string_view b) {
        return a.size() == b.size() &&
               std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
                   return std::tolower(static_cast<unsigned char>(x)) ==
                          std::tolower(static_cast<unsigned char>(y));
               });
    };
    for (usize i = 1; i + name.size() < tag.size(); ++i) {
        // Attribute names start on a delimiter, so `index` never matches the
        // tail of another attribute's name.
        if (std::isspace(static_cast<unsigned char>(tag[i - 1])) == 0)
            continue;
        if (!equalsFold(tag.substr(i, name.size()), name))
            continue;
        usize j = i + name.size();
        while (j < tag.size() && std::isspace(static_cast<unsigned char>(tag[j])) != 0)
            ++j;
        if (j >= tag.size() || tag[j] != '=')
            continue;
        ++j;
        while (j < tag.size() && std::isspace(static_cast<unsigned char>(tag[j])) != 0)
            ++j;
        if (j >= tag.size() || tag[j] != '"')
            continue;
        const usize close = tag.find('"', j + 1);
        if (close == std::string_view::npos)
            return std::nullopt;
        return tag.substr(j + 1, close - j - 1);
    }
    return std::nullopt;
}

/// Lowercased, `/`-separated, leading separators trimmed. Both halves of the
/// join arrive spelled differently — the catalog writes
/// `Assets\Units\Heroes\X.m3`, the storage lists
/// `mods/heroes.stormmod/base.stormassets/assets/units/heroes/x.m3` — and this
/// is the form they have in common.
std::string Normalize(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in)
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(c == '\\' ? '/' : c)));
    usize start = 0;
    while (start < out.size() && out[start] == '/')
        ++start;
    out.erase(0, start);
    return out;
}

/// The `assets/...` tail of a normalised path, which is what the catalog names
/// and what every mod root ends with.
///
/// Searched as `/assets/` rather than `assets/`: a StarCraft II mod directory is
/// called `base.sc2assets` and a Heroes one `base.stormassets`, both of which
/// contain the bare substring.
std::string_view AssetTail(std::string_view norm) {
    const usize at = norm.find("/assets/");
    if (at != std::string_view::npos)
        return norm.substr(at + 1);
    if (norm.rfind("assets/", 0) == 0)
        return norm;
    return {};
}

std::string_view BaseName(std::string_view norm) {
    const usize slash = norm.rfind('/');
    return slash == std::string_view::npos ? norm : norm.substr(slash + 1);
}

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// One catalog entry as it was written, before inheritance is resolved.
struct RawEntry {
    std::string parent;
    std::string model;
    std::string facial;
    std::string lighting;
    /// `default="1"`: a template its children instance, never a model itself.
    bool isDefault = false;
    /// The `##name##` values it sets, by lowercase name: a `<?token?>`'s
    /// default, or an attribute of its own tag (`Race="Zerg"`).
    std::map<std::string, std::string> tokens;
    // A RequiredAnims tag. `index < 0` is the plain appending form; a
    // non-negative index SETS that slot, which is how a skin overrides one of
    // its parent's files and keeps the rest (see the header).
    struct Op {
        int index = -1;
        bool removed = false;
        std::string value;
    };
    std::vector<Op> ops;
};

/// The token values an entry sets into @p out: each `<?token id= value=?>` in
/// its body, then each attribute of its tag but id, parent and default, which
/// is how an instance sets a template's token.
void ReadTokens(std::string_view head, std::string_view body, std::map<std::string, std::string>& out) {
    for (usize at = body.find("<?token"); at != std::string_view::npos; at = body.find("<?token", at + 1)) {
        const usize end = body.find("?>", at);
        if (end == std::string_view::npos)
            break;
        const std::string_view tag = body.substr(at, end - at + 2);
        const auto id = Attr(tag, "id");
        const auto value = Attr(tag, "value");
        if (id && value)
            out[Lower(*id)] = std::string(*value);
    }
    const auto space = [&](usize i) { return std::isspace(static_cast<unsigned char>(head[i])) != 0; };
    usize i = 1;
    while (i < head.size() && !space(i) && head[i] != '>' && head[i] != '/')
        ++i;
    while (i < head.size()) {
        while (i < head.size() && space(i))
            ++i;
        const usize name = i;
        while (i < head.size() && head[i] != '=' && !space(i) && head[i] != '>' && head[i] != '/')
            ++i;
        if (i == name)
            break;
        const std::string key = Lower(head.substr(name, i - name));
        while (i < head.size() && space(i))
            ++i;
        if (i >= head.size() || head[i] != '=')
            break;
        ++i;
        while (i < head.size() && space(i))
            ++i;
        if (i >= head.size() || head[i] != '"')
            break;
        const usize close = head.find('"', i + 1);
        if (close == std::string_view::npos)
            break;
        if (key != "id" && key != "parent" && key != "default")
            out[key] = std::string(head.substr(i + 1, close - i - 1));
        i = close + 1;
    }
}

/// @p path as an instance @p id reads it: `##id##` is the id, another
/// `##name##` its token, names case ignored. A token nothing sets is left.
std::string Expand(std::string_view path, std::string_view id, const std::map<std::string, std::string>& tokens) {
    std::string out;
    usize i = 0;
    while (i < path.size()) {
        const usize open = path.find("##", i);
        const usize close = open == std::string_view::npos ? open : path.find("##", open + 2);
        if (close == std::string_view::npos) {
            out.append(path.substr(i));
            break;
        }
        out.append(path.substr(i, open - i));
        const std::string name = Lower(path.substr(open + 2, close - open - 2));
        if (name == "id")
            out.append(id);
        else if (const auto it = tokens.find(name); it != tokens.end())
            out.append(it->second);
        else
            out.append(path.substr(open, close + 2 - open));
        i = close + 2;
    }
    return out;
}

void ParseCatalog(std::string_view xml, std::unordered_map<std::string, RawEntry>& out) {
    usize at = 0;
    while ((at = FindElement(xml, "CModel", at)) != std::string_view::npos) {
        const usize tagEnd = FindTagEnd(xml, at);
        if (tagEnd == std::string_view::npos)
            return;
        const std::string_view head = xml.substr(at, tagEnd - at + 1);
        const bool selfClosing = tagEnd > 0 && xml[tagEnd - 1] == '/';

        std::string_view body;
        usize next = tagEnd + 1;
        if (!selfClosing) {
            // CModel entries never nest, so the first close is this one's.
            const usize close = xml.find("</CModel", tagEnd);
            if (close == std::string_view::npos)
                return;
            body = xml.substr(tagEnd + 1, close - tagEnd - 1);
            next = close + 1;
        }
        at = next;

        const auto id = Attr(head, "id");
        if (!id || id->empty())
            continue;

        // Later files override earlier ones for the same id, and a mod that
        // only adjusts an entry writes just the fields it changes — so this
        // accumulates rather than replaces.
        RawEntry& rec = out[std::string(*id)];
        if (const auto parent = Attr(head, "parent"); parent && !parent->empty())
            rec.parent.assign(*parent);
        if (const auto isDefault = Attr(head, "default"); isDefault && *isDefault == "1")
            rec.isDefault = true;
        ReadTokens(head, body, rec.tokens);
        if (body.empty())
            continue;

        if (const usize m = FindElement(body, "Model", 0); m != std::string_view::npos) {
            const usize e = FindTagEnd(body, m);
            if (e != std::string_view::npos) {
                if (const auto v = Attr(body.substr(m, e - m + 1), "value"); v && !v->empty())
                    rec.model.assign(*v);
            }
        }

        if (const usize f = FindElement(body, "FacialController", 0); f != std::string_view::npos) {
            const usize e = FindTagEnd(body, f);
            if (e != std::string_view::npos) {
                if (const auto v = Attr(body.substr(f, e - f + 1), "value"); v && !v->empty())
                    rec.facial.assign(*v);
            }
        }

        if (const usize l = FindElement(body, "Lighting", 0); l != std::string_view::npos) {
            const usize e = FindTagEnd(body, l);
            if (e != std::string_view::npos) {
                if (const auto v = Attr(body.substr(l, e - l + 1), "value"); v && !v->empty())
                    rec.lighting.assign(*v);
            }
        }

        // `RequiredAnims` and `RequiredAnimsEx` are the same field in two
        // spellings; FindElement's delimiter rule would reject the second under
        // the first's name, so both are walked.
        for (std::string_view name : {std::string_view("RequiredAnims"),
                                      std::string_view("RequiredAnimsEx")}) {
            usize t = 0;
            while ((t = FindElement(body, name, t)) != std::string_view::npos) {
                const usize e = FindTagEnd(body, t);
                if (e == std::string_view::npos)
                    break;
                const std::string_view tag = body.substr(t, e - t + 1);
                t = e + 1;

                RawEntry::Op op;
                if (const auto idx = Attr(tag, "index"); idx && !idx->empty()) {
                    int slot = -1;
                    const auto [ptr, ec] =
                        std::from_chars(idx->data(), idx->data() + idx->size(), slot);
                    (void)ptr;
                    if (ec != std::errc{} || slot < 0)
                        continue;
                    op.index = slot;
                }
                if (const auto rm = Attr(tag, "removed"); rm && *rm == "1")
                    op.removed = true;
                const auto v = Attr(tag, "value");
                const auto f = Attr(tag, "FilePath");
                if (v && !v->empty())
                    op.value.assign(*v);
                else if (f && !f->empty())
                    op.value.assign(*f);
                if (op.value.empty() && !op.removed)
                    continue;
                rec.ops.push_back(std::move(op));
            }
        }
    }
}

/// An entry with `parent=` resolved.
struct ResolvedEntry {
    std::string model;
    std::vector<std::string> anims;
    std::string facial;
    /// The nameless default `CModel` of the core catalog, which every entry
    /// inherits, lights a model with the `CLight` of its own id.
    std::string lighting = "##id##";
    std::map<std::string, std::string> tokens;
};

/// The effective values of @p id.
///
/// @p depth guards a catalog that names itself, directly or in a ring — which
/// no shipped one does, but a mod is user content.
void Resolve(const std::unordered_map<std::string, RawEntry>& raw, const std::string& id, ResolvedEntry& out,
             int depth = 0) {
    const auto it = raw.find(id);
    if (it == raw.end() || depth > 32)
        return;
    const RawEntry& rec = it->second;
    if (!rec.parent.empty())
        Resolve(raw, rec.parent, out, depth + 1);
    if (!rec.model.empty())
        out.model = rec.model;
    if (!rec.facial.empty())
        out.facial = rec.facial;
    if (!rec.lighting.empty())
        out.lighting = rec.lighting;
    for (const auto& [name, value] : rec.tokens)
        out.tokens[name] = value;
    auto& anims = out.anims;
    for (const auto& op : rec.ops) {
        if (op.index >= 0) {
            const auto slot = static_cast<usize>(op.index);
            if (slot >= anims.size())
                anims.resize(slot + 1);
            anims[slot] = op.removed ? std::string{} : op.value;
        } else if (!op.removed) {
            anims.push_back(op.value);
        }
    }
}

/// @p id folded as a file name compares with it: lower case, no underscores.
std::string FoldName(std::string_view id) {
    std::string out = Lower(id);
    std::erase(out, '_');
    return out;
}

/// What the lookups try for a path, in turn: its `assets/` tail, the path as
/// it stands, and its file name, for a model out of a flat extraction.
std::array<std::string, 3> KeysOf(const ContentRef& modelRef) {
    const std::string norm = Normalize(modelRef.path);
    return {std::string(AssetTail(norm)), norm, std::string(BaseName(norm))};
}

/// Adds each file name one value of @p byModel alone goes by as a key of its own.
void AddFileNames(std::unordered_map<std::string, std::string>& byModel) {
    std::unordered_map<std::string, std::string> byName;
    std::unordered_set<std::string> ambiguous;
    for (const auto& [key, value] : byModel) {
        const std::string name(BaseName(key));
        const auto [it, added] = byName.emplace(name, value);
        if (!added && it->second != value)
            ambiguous.insert(name);
    }
    for (const auto& [name, value] : byName)
        if (ambiguous.count(name) == 0)
            byModel.emplace(name, value);
}

} // namespace

namespace {

// Enough for the two a session reaches, and a bound rather than a budget.
constexpr usize kMaxCachedIndexes = 4;

} // namespace

void Sc2ModelCatalog::SetContentProvider(io::IContentProvider* provider) {
    const io::InstallRef from(provider);
    const bool same = from.Same(from_);
    from_ = from;
    if (same)
        return;
    byModel_ = {};
    events_.reset();
    loaded_ = false;
    if (from_.key.empty())
        return;
    for (const Cached& cached : cache_) {
        if (cached.installKey != from_.key)
            continue;
        // Already read for this install — by the other provider, or by this one
        // before the host pointed it elsewhere and back.
        byModel_ = *cached.index;
        events_ = cached.events;
        loaded_ = true;
        return;
    }
}

void Sc2ModelCatalog::Clear() {
    byModel_ = {};
    events_.reset();
    loaded_ = false;
    cache_.clear();
}

bool Sc2ModelCatalog::Prewarm(io::ProgressMonitor* progress) {
    return Build(progress);
}

void Sc2ModelCatalog::Read(Prepared& prepared, io::ProgressMonitor* progress) {
    if (prepared.from.provider)
        prepared.index =
            std::make_shared<const Index>(ReadIndex(*prepared.from.provider, progress, &prepared.events));
}

void Sc2ModelCatalog::Adopt(Prepared&& prepared) {
    if (!prepared.index)
        return;
    Remember(prepared.from.key, prepared.index, prepared.events);
    if (loaded_ || !prepared.from.Same(from_))
        return;
    byModel_ = *prepared.index;
    events_ = prepared.events;
    loaded_ = true;
}

const Sc2EventData* Sc2ModelCatalog::Events() {
    Build(nullptr);
    return events_.get();
}

void Sc2ModelCatalog::Remember(const std::string& installKey, std::shared_ptr<const Index> index,
                               std::shared_ptr<const Sc2EventData> events) {
    // Remembered under the install, so the other provider over the same one
    // adopts it instead of reading 5,477 files again.
    if (installKey.empty() || index->empty())
        return;
    std::erase_if(cache_, [&](const Cached& entry) { return entry.installKey == installKey; });
    cache_.insert(cache_.begin(), {installKey, std::move(index), std::move(events)});
    if (cache_.size() > kMaxCachedIndexes)
        cache_.resize(kMaxCachedIndexes);
}

bool Sc2ModelCatalog::Build(io::ProgressMonitor* progress) {
    if (loaded_)
        return !byModel_.empty();
    if (!from_.provider)
        return false;
    // Set before the work, not after: a storage with no catalog in it must not
    // re-walk its whole listing on every model that misses.
    loaded_ = true;
    byModel_ = ReadIndex(*from_.provider, progress, &events_);
    if (!byModel_.empty())
        Remember(from_.key, std::make_shared<const Index>(byModel_), events_);
    return !byModel_.empty();
}

Sc2ModelCatalog::Index Sc2ModelCatalog::ReadIndex(io::IContentProvider& provider,
                                                  io::ProgressMonitor* progress,
                                                  std::shared_ptr<const Sc2EventData>* events) {
    Index index;

    // Indeterminate until the listing says how many files there are — the walk
    // itself is the slow half on a cold storage.
    if (progress)
        progress->Begin("Reading the model catalog");

    // Every name of the install, 316k of them on Heroes, to keep ~5,700: a name
    // is only copied once it is known to be one. That is why a host reads it
    // on a task (Sc2ModelCatalog::Read).
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::string> catalogs;
    const auto consider = [&](std::string_view stored) {
        constexpr std::string_view kXml = ".xml";
        if (stored.size() < kXml.size() ||
            !std::equal(kXml.begin(), kXml.end(), stored.end() - kXml.size(), [](char want, char c) {
                return want == static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }))
            return;
        // `.sc2data` and `.stormdata` differ; `/gamedata/` does not.
        if (std::string path = io::ToListingPath(stored); path.find("/gamedata/") != std::string::npos)
            catalogs.push_back(std::move(path));
    };
    if (const auto* files = dynamic_cast<const io::FileContentProvider*>(&provider))
        files->ForEachStoredFile(consider);
    else
        for (const std::string& path : provider.ListFiles({}, /*recursive*/ true))
            consider(path);
    if (catalogs.empty())
        return index; // no GameData here — a Warcraft III root, or a loose folder
    // Read order is the override order for an id declared twice, so it has to be
    // stable across runs, and the names came in none.
    std::sort(catalogs.begin(), catalogs.end());
    catalogs.erase(std::unique(catalogs.begin(), catalogs.end()), catalogs.end());

    if (progress)
        progress->Begin("Reading the model catalog", catalogs.size());

    const auto t1 = std::chrono::steady_clock::now();
    // StarCraft II and Heroes, each in its own id space: a StarCraft II storage
    // carries Heroes' data too, and its `NovaPortrait` is another model.
    std::unordered_map<std::string, RawEntry> raw[2];
    const auto gameOf = [](const std::string& path) {
        return path.find(".stormdata/") != std::string::npos ? 1 : 0;
    };
    usize read = 0;
    // The sound and light catalogs the events name, kept to be added in load
    // order once every file is in: this one reads by path, and an id two mods
    // define is edited in the order the game loads them.
    std::unordered_map<std::string, std::vector<u8>> eventFiles;
    const auto keepsEvents = [&](const std::string& path) {
        return events && (path.ends_with("/sounddata.xml") || path.ends_with("/lightdata.xml"));
    };

    // In `catalogs` order, which is what makes an id declared twice resolve the
    // same way every run. A window bounds what is in memory at once: the whole
    // Heroes catalog is ~90 MB of XML, and none of it is needed once parsed.
    std::vector<ContentRef> refs;
    refs.reserve(catalogs.size());
    for (const std::string& path : catalogs)
        refs.push_back(ContentRef::FromPath(path));
    io::ReadFiles(provider, refs,
                  [&](usize i, io::RequestResult&& r) {
                      if (r.data.empty())
                          return;
                      ++read;
                      ParseCatalog(std::string_view(reinterpret_cast<const char*>(r.data.data()), r.data.size()),
                                   raw[gameOf(catalogs[i])]);
                      if (keepsEvents(catalogs[i]))
                          eventFiles.emplace(catalogs[i], std::move(r.data));
                  },
                  {.window = 256, .progress = progress});

    // Basenames that two different models share are dropped rather than
    // guessed at. None do in either shipped catalog, which is what makes the
    // fallback in LookupKey's second chance safe; the guard is so a future
    // catalog cannot make it quietly wrong.
    std::unordered_map<std::string, const std::vector<std::string>*> byName;
    std::unordered_set<std::string> ambiguous;
    // The lights each portrait's entries name: several may share the model.
    struct NamedLights {
        usize game = 0;
        std::vector<std::string> ids;
    };
    std::unordered_map<std::string, NamedLights> lights;

    for (usize g = 0; g < std::size(raw); ++g) {
        const auto& game = raw[g];
        for (const auto& [id, rec] : game) {
            ResolvedEntry entry;
            Resolve(game, id, entry);
            auto& [model, anims, facial, lighting, tokens] = entry;
            const bool lit = !rec.isDefault && !model.empty() && Lower(model).find("portrait") != std::string::npos;
            if (model.empty() || (anims.empty() && facial.empty() && !lit))
                continue;
            // An instance reads its template's `##id##` / `##race##` paths with its
            // own id and tokens: most portraits take their model and face from
            // `FXAPortrait` or `Portrait` that way. A template itself is abstract,
            // and a path a token is still missing from names no file. Left in,
            // either collects every skin's animations onto one unreachable key —
            // 110 files on one of the three shipped catalogs.
            if (!rec.isDefault) {
                model = Expand(model, id, tokens);
                facial = Expand(facial, id, tokens);
                for (std::string& a : anims)
                    a = Expand(a, id, tokens);
            }
            if (model.find("##") != std::string::npos)
                continue;

            const std::string modelNorm = Normalize(model);
            const std::string_view modelTail = AssetTail(modelNorm);
            const std::string modelKey(modelTail.empty() ? std::string_view(modelNorm) : modelTail);
            if (lit) {
                NamedLights& named = lights[modelKey];
                named.game = g;
                named.ids.push_back(Expand(lighting, id, tokens));
            }
            if (!facial.empty() && facial.find("##") == std::string::npos) {
                const std::string fn = Normalize(facial);
                const std::string_view ftail = AssetTail(fn);
                index.facial.emplace(modelKey, ftail.empty() ? fn : std::string(ftail));
            }

            std::vector<std::string> files;
            for (const std::string& a : anims) {
                if (a.empty())
                    continue;
                const std::string an = Normalize(a);
                const std::string_view atail = AssetTail(an);
                files.emplace_back(atail.empty() ? std::string_view(an) : atail);
            }
            if (files.empty())
                continue;

            const std::string norm = Normalize(model);
            const std::string_view tail = AssetTail(norm);
            // Several catalog entries name one model — a skin and its portrait
            // addition, say — so this unions, and a file already listed is not
            // listed twice.
            auto& slot = index.anims[std::string(tail.empty() ? std::string_view(norm) : tail)];
            for (std::string& f : files) {
                if (std::find(slot.begin(), slot.end(), f) == slot.end())
                    slot.push_back(std::move(f));
            }
        }
    }

    for (const auto& [key, anims] : index.anims) {
        const std::string name(BaseName(key));
        const auto it = byName.find(name);
        if (it == byName.end())
            byName.emplace(name, &anims);
        else if (*it->second != anims)
            ambiguous.insert(name);
    }
    // Fold the unambiguous basenames in as their own keys, so a model opened
    // out of a flat extraction — where there is no `assets/` prefix to key on —
    // still finds its animations.
    for (const auto& [name, anims] : byName) {
        if (ambiguous.count(name) != 0 || index.anims.count(name) != 0)
            continue;
        index.anims.emplace(name, *anims);
    }
    AddFileNames(index.facial);

    if (events) {
        auto data = std::make_shared<Sc2EventData>();
        for (const bool heroes : {false, true}) {
            const auto add = [&](std::string_view file, auto& catalog) {
                for (const std::string& path : io::Sc2GameDataCatalogs(catalogs, heroes, file)) {
                    const auto it = eventFiles.find(path);
                    if (it != eventFiles.end())
                        catalog.Add(std::string_view(reinterpret_cast<const char*>(it->second.data()),
                                                     it->second.size()));
                }
            };
            add("sounddata.xml", data->sounds[heroes ? 1 : 0]);
            add("lightdata.xml", data->lights[heroes ? 1 : 0]);
            data->portraitLights[heroes ? 1 : 0] = data->lights[heroes ? 1 : 0].Portraits();
            data->dailyLights[heroes ? 1 : 0] = data->lights[heroes ? 1 : 0].Daily();
        }
        for (auto& [key, named] : lights) {
            // An id no light has falls to DefaultLight in the game, which is what
            // no light of its own is lit by here. Of several, the entry named as
            // the file is, else the first by name.
            std::erase_if(named.ids, [&](const std::string& id) { return !data->lights[named.game].Has(id); });
            if (named.ids.empty())
                continue;
            const std::string_view file = BaseName(key);
            const std::string own = FoldName(file.substr(0, file.rfind('.')));
            const auto rank = [&](const std::string& id) { return std::pair(FoldName(id) != own, std::string_view(id)); };
            index.light.emplace(key, *std::min_element(named.ids.begin(), named.ids.end(), [&](const auto& a, const auto& b) {
                                    return rank(a) < rank(b);
                                }));
        }
        AddFileNames(index.light);
        *events = std::move(data);
    }

    const auto t2 = std::chrono::steady_clock::now();
    using Ms = std::chrono::milliseconds;
    std::printf("[sc2] model catalog: %zu of %zu GameData files read, %zu models with "
                "external animations (list %lldms, read+parse %lldms)\n",
                read, catalogs.size(), index.anims.size(),
                static_cast<long long>(std::chrono::duration_cast<Ms>(t1 - t0).count()),
                static_cast<long long>(std::chrono::duration_cast<Ms>(t2 - t1).count()));
    return index;
}

const std::vector<std::string>& Sc2ModelCatalog::AnimationsFor(const ContentRef& modelRef) const {
    static const std::vector<std::string> kNone;
    if (!modelRef.IsPath() || modelRef.path.empty())
        return kNone;
    const std::string norm = Normalize(modelRef.path);
    const std::string_view tail = AssetTail(norm);
    if (!tail.empty()) {
        const auto it = byModel_.anims.find(std::string(tail));
        if (it != byModel_.anims.end())
            return it->second;
    }
    if (const auto it = byModel_.anims.find(norm); it != byModel_.anims.end())
        return it->second;
    // Last chance: the file's own name. A model opened from a flat extraction
    // has no mod path to key on, and no two catalog models share a basename.
    const auto it = byModel_.anims.find(std::string(BaseName(norm)));
    return it != byModel_.anims.end() ? it->second : kNone;
}

std::string Sc2ModelCatalog::FacialControllerFor(const ContentRef& modelRef) {
    if (!modelRef.IsPath() || modelRef.path.empty())
        return {};
    Build(nullptr);
    for (const std::string& key : KeysOf(modelRef))
        if (const auto it = byModel_.facial.find(key); !key.empty() && it != byModel_.facial.end())
            return it->second;
    return {};
}

std::string Sc2ModelCatalog::PortraitLightFor(const ContentRef& modelRef) {
    // Before the build, which only a portrait is worth.
    if (!modelRef.IsPath() || Lower(modelRef.path).find("portrait") == std::string::npos)
        return {};
    Build(nullptr);
    for (const std::string& key : KeysOf(modelRef))
        if (const auto it = byModel_.light.find(key); !key.empty() && it != byModel_.light.end())
            return it->second;
    return {};
}

usize Sc2ModelCatalog::Apply(io::M3ModelAdapter& adapter, const ContentRef& modelRef) {
    if (!from_.provider || !modelRef.IsPath() || modelRef.path.empty())
        return 0;
    // A host that never prewarmed still gets the right answer, just on this
    // thread. Cheap on the second model: Build sets loaded_ before it works.
    Build(nullptr);

    const std::vector<std::string>& wanted = AnimationsFor(modelRef);
    if (wanted.empty())
        return 0;

    usize attached = 0;
    for (const std::string& rel : wanted) {
        // The catalog path as it stands: CascSource retries a relative
        // `assets\...` read under every mod root it learned, which is the same
        // mechanism that resolves an `.m3`'s own texture names.
        auto bytes = from_.provider->ReadFile(ContentRef::FromPath(rel));
        if (!bytes || bytes->empty()) {
            // A flat extraction has the file but not the path. The catalog
            // named it exactly; only where to look for it is in question.
            const std::string_view name = BaseName(rel);
            const std::string norm = Normalize(modelRef.path);
            const usize slash = norm.rfind('/');
            if (slash != std::string::npos) {
                bytes = from_.provider->ReadFile(
                    ContentRef::FromPath(norm.substr(0, slash + 1) + std::string(name)));
            }
            if (!bytes || bytes->empty())
                bytes = from_.provider->ReadFile(ContentRef::FromPath(std::string(name)));
        }
        if (!bytes || bytes->empty())
            continue;

        // The label is what rejects a double attach, so it has to identify the
        // file rather than describe it — two heroes' `..._PortraitAnims.m3a`
        // are different files.
        std::string label(BaseName(rel));
        if (const usize dot = label.rfind('.'); dot != std::string::npos)
            label.erase(dot);
        if (adapter.AttachAnimationFile(std::move(label), *bytes))
            ++attached;
    }
    return attached;
}

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes
