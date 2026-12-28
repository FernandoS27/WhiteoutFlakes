#include "renderer/assets/asset_fetch.h"

#include "whiteout/flakes/content_provider.h"

#if WDX_ENABLE_D4
#include "io/d4/d4_paths.h"
#include "io/d4/d4_texture.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_texture.h"
#endif

#include <whiteout/utils/task_chain.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::renderer::assets {

namespace {

/// The names @p need's file may be stored under, the likeliest first.
std::vector<ContentRef> CandidatesOf(const AssetManager::NeedInfo& need) {
    // A fileDataID resolves in the root manifest or not at all: there is no
    // name to vary.
    if (need.ref.IsFileId())
        return {need.ref};

    std::vector<std::string> names{need.ref.path};
    // Particle assets often reference .pkb but ship as .pkfx, or vice versa.
    if (need.kind == AssetKind::Effect)
        if (const usize dot = need.ref.path.find_last_of('.'); dot != std::string::npos)
            names.push_back(need.ref.path.substr(0, dot) + (need.ref.path.substr(dot) == ".pkb" ? ".pkfx" : ".pkb"));

    // Corn-fx paths bake the mod's name in ("_hd.w3mod/Textures/FX/..."), which
    // the storage's own chain of mods does not resolve. Newest overlay first,
    // as the chain is. The manager has lowered the case and the separators.
    static constexpr std::string_view kModPrefixes[] = {"_de.w3mod/", "_hd.w3mod/", "_deprecated.w3mod/"};
    std::vector<ContentRef> out;
    for (const std::string& name : names) {
        out.push_back(ContentRef::FromPath(name));
        for (const std::string_view prefix : kModPrefixes)
            if (name.size() > prefix.size() && name.starts_with(prefix))
                out.push_back(ContentRef::FromPath(name.substr(prefix.size())));
    }
    return out;
}

/// @p ref as the scene that asked for it reads it.
io::RequestResult ReadUnder(io::IContentProvider& provider, const ContentRef& ref, Wc3ArtTier tier) {
    if (provider.ReadsDirect())
        return provider.ReadDirect(ref, tier);
    // Only the provider's own setting names the tier here; the scene's returns
    // with the read.
    const Wc3ArtTier own = provider.ArtTier();
    provider.SetArtTier(tier);
    io::RequestResult result;
    if (auto bytes = provider.ReadFile(ref, &result.actualExt)) {
        result.data = std::move(*bytes);
        result.ok = true;
    }
    provider.SetArtTier(own);
    return result;
}

/// @p need's bytes, whole enough to decode without the provider.
io::RequestResult ReadNeed(io::IContentProvider& provider, const AssetManager::NeedInfo& need) {
    io::RequestResult read;
#if WDX_ENABLE_OVERWATCH
    // Made of textures, and no file.
    if (need.kind == AssetKind::Texture && io::OwIsMadePath(need.ref.path)) {
        if (auto made = io::OwReadTexture(provider, need.ref.path)) {
            read.data = std::move(*made);
            read.ok = true;
        }
        return read;
    }
#endif
    for (const ContentRef& ref : CandidatesOf(need)) {
        read = ReadUnder(provider, ref, need.tier);
        read.ok = read.ok && !read.data.empty();
        if (read.ok)
            break;
    }
    if (!read.ok || need.kind != AssetKind::Texture || need.ref.IsFileId())
        return read;
#if WDX_ENABLE_D4
    // A Diablo IV `.tex` only describes the texture: its mips are in two more
    // files, read here, where the provider may be asked.
    if (io::D4IsCascPath(need.ref.path) && io::D4IsMetaTexture(read.data))
        if (auto bundle = io::D4ReadTexture(provider, need.ref.path, read.data))
            read.data = std::move(*bundle);
#endif
#if WDX_ENABLE_OVERWATCH
    // Overwatch's large mips are in files of their own as well.
    if (io::OwIsTexturePath(need.ref.path))
        if (auto bundle = io::OwReadTexture(provider, need.ref.path, read.data))
            read.data = std::move(*bundle);
#endif
    return read;
}

/// A miss is remembered, so a host can tell "not found" from "not asked for
/// yet" (EffectView::AssetState).
void Hand(AssetManager& assets, const AssetManager::NeedInfo& need, const io::RequestResult& read) {
    if (!read.ok ||
        !assets.ApplyPreparedFor(need.kind, need.subKind, need.ref, need.tier, read.data, read.actualExt))
        assets.MarkMissing(need.kind, need.subKind, need.ref, need.tier);
}

} // namespace

void FetchAssets(AssetManager& assets, std::span<const AssetFetch> fetches, interfaces::WorkerPool* workers) {
    struct Item {
        const AssetFetch* fetch;
        io::RequestResult read;
    };
    // What any thread may read, and what only this one may.
    std::vector<Item> any, own;
    std::unordered_map<ContentRef, std::vector<const AssetFetch*>> asked;
    for (const AssetFetch& fetch : fetches) {
        const AssetManager::NeedInfo& need = fetch.need;
        if (!fetch.provider || need.kind == AssetKind::Data)
            continue;
        // One read serves every slot of the file, so it is not read again for a
        // texture wanted in both colour spaces.
        std::vector<const AssetFetch*>& same = asked[need.ref];
        if (std::any_of(same.begin(), same.end(), [&](const AssetFetch* f) {
                return f->provider == fetch.provider && f->need.kind == need.kind &&
                       f->need.subKind == need.subKind && f->need.tier == need.tier;
            }))
            continue;
        same.push_back(&fetch);
        (fetch.provider->ReadsDirect() ? any : own).push_back({&fetch, {}});
    }

    const auto fetchOne = [&](Item& item) {
        item.read = ReadNeed(*item.fetch->provider, item.fetch->need);
        // A child model is built through its scene, which is this thread's.
        if (item.fetch->need.kind == AssetKind::Model)
            return;
        Hand(assets, item.fetch->need, item.read);
        item.read = {};
    };
    // The read that opens an install is made here, not by a worker.
    usize begun = 0;
    while (begun < any.size() && !any[begun].fetch->provider->ReadsAtOnce())
        fetchOne(any[begun++]);
    ::whiteout::utils::parallelFor(workers, any.size() - begun, [&](usize i) { fetchOne(any[begun + i]); });
    for (Item& item : own)
        fetchOne(item);
    for (std::vector<Item>* items : {&any, &own})
        for (const Item& item : *items)
            if (item.fetch->need.kind == AssetKind::Model)
                Hand(assets, item.fetch->need, item.read);
}

} // namespace whiteout::flakes::renderer::assets
