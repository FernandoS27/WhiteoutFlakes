#include "dbg_print.h"
#include "io/wc3/replaceable_resolver.h"
#include "renderer/assets/asset_manager.h"
#include "renderer/assets/replaceable_texture_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/assets/texture_stub.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/replaceable_paths.h"
#include "whiteout/flakes/util/team_glow_data.h"

#include <cstdio>
#include <utility>

namespace whiteout::flakes::renderer::assets {

using namespace ::whiteout::flakes::renderer::model;
using namespace ::whiteout::flakes::io;

namespace {

inline u8 Red(u32 bgr) noexcept {
    return (u8)(bgr & 0xFF);
}
inline u8 Green(u32 bgr) noexcept {
    return (u8)((bgr >> 8) & 0xFF);
}
inline u8 Blue(u32 bgr) noexcept {
    return (u8)((bgr >> 16) & 0xFF);
}
} // namespace

ReplaceableTextureManager::ReplaceableTextureManager(gfx::IGFXDevice& gfx,
                                                     TextureAssetManager& textures)
    : gfx_(gfx), textures_(textures) {}

void ReplaceableTextureManager::SetContentProvider(IContentProvider* p) {
    contentProvider_ = p;
    // The Warcraft III lookup tables the manager reads (terrain SLK, splat,
    // ubersplat, spawn, sound) used to load right here, which is device-init
    // time. They live in that game's archives, so reading them is what opens a
    // Warcraft III install — and this runs whether or not the session ever
    // touches Warcraft III content. RenderService::EnsureWc3GameData loads
    // them from the paths that actually do.
}

ReplaceableTextureManager::~ReplaceableTextureManager() {
    // Deliberately NOT Shutdown(): that destroys GPU textures through `gfx_`,
    // and by the time this runs RenderService::Impl has already destroyed the
    // device. The virtual call then dispatches through a freed vtable and the
    // process dies here, which is what a host dropping a Renderer soon after
    // loading a model used to hit. The GPU memory goes with the device anyway.
}

void ReplaceableTextureManager::Shutdown() {
    auto destroyAll = [&](std::unordered_map<u32, gfx::TextureHandle>& m) {
        for (auto& [k, h] : m)
            if (h != gfx::TextureHandle::Invalid)
                gfx_.Destroy(h);
        m.clear();
    };
    destroyAll(hdSwatchByColor_);
    destroyAll(sdTeamColorByColor_);
    destroyAll(sdTeamGlowByColor_);

    slots_.clear();
    unsettled_ = 0;
}

void ReplaceableTextureManager::RebakeDirtyActors() {
    if (unsettled_ != 0)
        StepMissingFiles();
    bool anyRebaked = false;
    for (auto& [id, e] : slots_) {
        if (!e.actor || !e.actor->teamColorDirty)
            continue;
        for (const Slot& s : e.slots)
            if (!s.FileBacked())
                BakeSlot(*e.actor, s);
        e.actor->teamColorDirty = false;
        anyRebaked = true;
    }
    if (anyRebaked)
        dirty_.store(true);
}

void ReplaceableTextureManager::StepMissingFiles() {
    unsettled_ = 0;
    for (auto& [id, e] : slots_) {
        for (Slot& s : e.slots) {
            if (s.settled)
                continue;
            // What the last staging bound, once it was uploaded.
            const auto* textures = e.actor && !e.actor->render.stagedDirty ? e.actor->render.textures.get() : nullptr;
            if (textures && textures->Loaded(s.textureId)) {
                s.settled = true;
                continue;
            }
            if (textures && textures->Missing(s.textureId)) {
                ++s.file;
                StageFile(*e.actor, s);
                dirty_.store(true);
            }
            if (!s.settled)
                ++unsettled_;
        }
    }
}

void ReplaceableTextureManager::RereadFiles() {
    for (auto& [id, e] : slots_) {
        for (Slot& s : e.slots) {
            if (!e.actor || !s.FileBacked())
                continue;
            LookUpFiles(*e.actor, s);
            StageFile(*e.actor, s);
        }
    }
    dirty_.store(true);
}

void ReplaceableTextureManager::SetMapTextures(const io::Sc2MapTextures& textures) {
    if (textures == mapTextures_)
        return;
    mapTextures_ = textures;
    for (auto& [id, e] : slots_) {
        for (Slot& s : e.slots) {
            if (!e.actor || !io::IsSc2MapTexture(s.replaceableId))
                continue;
            LookUpFiles(*e.actor, s);
            StageFile(*e.actor, s);
            dirty_.store(true);
        }
    }
}

void ReplaceableTextureManager::SetTileset(io::Tileset ts, AssetManager& assets) {
    if (ts == io::GetCurrentTileset())
        return;
    io::SetCurrentTileset(ts);
    if (contentProvider_)
        assets.RefetchTextures(
            [this](const ContentRef& ref) { return ref.IsPath() && contentProvider_->VariesByTileset(ref.path); });
    RereadFiles();
}

void ReplaceableTextureManager::RegisterModelSlot(Actor& mi, const TextureData& texture) {
    Slot slot;
    slot.textureId = texture.textureId;
    slot.replaceableId = texture.replaceableId;
    slot.wrapFlags = texture.wrapFlags;
    slot.use = texture.replaceable;
    if (slot.replaceableId != 1 && slot.replaceableId != 2 && !slot.FileBacked())
        return;

    auto& entry = slots_[KeyOf(mi)];
    if (entry.actor && entry.actor != &mi) {
        // A new actor under a key still held: a respawn under a live handle.
        // The standing entry describes the OTHER actor's staged textures;
        // deduping against it would skip the bake that paints this actor's
        // slots. Start the entry over for the new actor.
        entry.slots.clear();
    }
    entry.actor = &mi;
    auto& list = entry.slots;

    for (Slot& s : list)
        if (s.textureId == slot.textureId && s.replaceableId == slot.replaceableId) {
            // Staged again, by an edit of the materials: the slot's own file.
            if (s.FileBacked())
                StageFile(mi, s);
            return;
        }
    for (const Slot& s : list)
        if (s.textureId == slot.textureId) {
            char msg[160];
            std::snprintf(msg, sizeof(msg),
                          "[WDEX replaceable] textureId %d registered with replaceableId %d AND %d "
                          "- second registration overwrites the first's pixels on bake.\n",
                          slot.textureId, s.replaceableId, slot.replaceableId);
            DbgPrint(msg);
            break;
        }
    Slot& added = list.emplace_back(std::move(slot));
    if (added.FileBacked()) {
        LookUpFiles(mi, added);
        StageFile(mi, added);
    } else {
        BakeSlot(mi, added);
    }
}

void ReplaceableTextureManager::UnregisterModel(Actor& mi) {
    auto it = slots_.find(KeyOf(mi));
    if (it == slots_.end())
        return;
    // Same rule as RegisterModelSlot: if another actor has since taken this
    // key's entry, the entry — and its pending loads — belong to that actor
    // now. Erasing it here would silently disable its team-color rebakes.
    if (it->second.actor && it->second.actor != &mi)
        return;
    slots_.erase(it);
}

void ReplaceableTextureManager::BakeSlot(Actor& mi, const Slot& slot) {
    const u8 r = Red(mi.teamColor);
    const u8 g = Green(mi.teamColor);
    const u8 b = Blue(mi.teamColor);

    StagedTexture& st = mi.render.stagedTextures[slot.textureId];
    st.replaceableId = slot.replaceableId;
    st.wrapFlags = slot.wrapFlags;
    st.format = gfx::Format::R8G8B8A8_UNORM;
    st.mipLevels = 1;
    mi.render.stagedDirty = true;

    if (slot.replaceableId == 2) {
        st.pixels = DecodeTeamGlow(r, g, b, st.width, st.height);
        return;
    }
    st.width = 4;
    st.height = 4;
    st.pixels.resize(64);
    for (i32 j = 0; j < 16; j++) {
        st.pixels[j * 4 + 0] = r;
        st.pixels[j * 4 + 1] = g;
        st.pixels[j * 4 + 2] = b;
        st.pixels[j * 4 + 3] = 255;
    }
}

void ReplaceableTextureManager::LookUpFiles(const Actor& mi, Slot& slot) {
    if (io::IsSc2MapTexture(slot.replaceableId)) {
        const auto at = static_cast<usize>(slot.replaceableId - io::kSc2MapTextureFirst);
        const std::string& standIn = io::Sc2StandInTextures()[at];
        slot.files.clear();
        if (!mapTextures_[at].empty() && mapTextures_[at] != standIn)
            slot.files.push_back(mapTextures_[at]);
        slot.files.push_back(standIn);
        slot.file = 0;
        return;
    }
    io::ReplaceableScene scene = sceneOf_ ? sceneOf_(mi) : io::ReplaceableScene{};
    scene.modelPath = slot.use.modelPath;
    scene.modelName = slot.use.modelName;
    slot.files = io::ResolveReplaceable(scene.Of(slot.replaceableId, slot.use.map)).files;
    slot.file = 0;
}

void ReplaceableTextureManager::StageFile(Actor& mi, Slot& slot) {
    const bool linear = slot.use.map == io::ReplaceableMap::Normal || slot.use.map == io::ReplaceableMap::Orm;
    StagedTexture st;
    st.replaceableId = slot.replaceableId;
    st.wrapFlags = slot.wrapFlags;
    st.linearData = linear;
    if (slot.file < slot.files.size()) {
        st.sharedKey = slot.files[slot.file];
        if (slot.settled)
            ++unsettled_;
        slot.settled = false;
    } else if (io::IsSc2MapTexture(slot.replaceableId)) {
        // Left missing: the material has a colour of its own for that.
        st.sharedKey = slot.files.back();
        slot.settled = true;
    } else {
        const auto pixel = StubPixelRGBA(slot.use.map == io::ReplaceableMap::Normal ? TextureChannelKind::Normal
                                         : slot.use.map == io::ReplaceableMap::Orm  ? TextureChannelKind::Orm
                                                                                    : TextureChannelKind::Diffuse);
        st.width = st.height = 1;
        st.pixels.assign(pixel.begin(), pixel.end());
        slot.settled = true;
        if (!slot.files.empty())
            std::fprintf(stderr, "[textures] no file for replaceable texture %d: '%s'\n", slot.replaceableId,
                         slot.files.front().c_str());
    }
    mi.render.stagedTextures[slot.textureId] = std::move(st);
    mi.render.stagedDirty = true;
}

gfx::TextureHandle ReplaceableTextureManager::GetHdSwatchTextureFor(u32 rgba) {
    auto it = hdSwatchByColor_.find(rgba);
    if (it != hdSwatchByColor_.end())
        return it->second;

    u32 px = rgba;
    auto h = gfx_.CreateTexture(
        {
            .width = 1,
            .height = 1,
            .format = gfx::Format::R8G8B8A8_UNORM,
            .usage = gfx::TextureUsage::ShaderResource,
        },
        &px);
    hdSwatchByColor_.emplace(rgba, h);
    return h;
}

gfx::TextureHandle ReplaceableTextureManager::GetSdTeamColorTextureFor(u32 rgba) {
    auto it = sdTeamColorByColor_.find(rgba);
    if (it != sdTeamColorByColor_.end())
        return it->second;

    u32 px[16];
    for (i32 i = 0; i < 16; ++i)
        px[i] = rgba;
    auto h = gfx_.CreateTexture(
        {
            .width = 4,
            .height = 4,
            .format = gfx::Format::R8G8B8A8_UNORM,
            .usage = gfx::TextureUsage::ShaderResource,
        },
        px);
    sdTeamColorByColor_.emplace(rgba, h);
    return h;
}

gfx::TextureHandle ReplaceableTextureManager::GetSdTeamGlowTextureFor(u32 rgba) {
    auto it = sdTeamGlowByColor_.find(rgba);
    if (it != sdTeamGlowByColor_.end())
        return it->second;

    const u8 r = (u8)(rgba & 0xFF);
    const u8 g = (u8)((rgba >> 8) & 0xFF);
    const u8 b = (u8)((rgba >> 16) & 0xFF);
    i32 w = 0, hgt = 0;
    std::vector<u8> pixels = DecodeTeamGlow(r, g, b, w, hgt);
    if (w <= 0 || hgt <= 0 || pixels.empty())
        return gfx::TextureHandle::Invalid;
    auto h = gfx_.CreateTexture(
        {
            .width = w,
            .height = hgt,
            .format = gfx::Format::R8G8B8A8_UNORM,
            .usage = gfx::TextureUsage::ShaderResource,
        },
        pixels.data());
    sdTeamGlowByColor_.emplace(rgba, h);
    return h;
}

} // namespace whiteout::flakes::renderer::assets
