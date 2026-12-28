#pragma once

#include "../gfx/gfx.h"
#include "io/sc2/sc2_terrain_data.h"
#include "io/wc3/replaceable_resolver.h"
#include "model/model_instance.h"
#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/replaceable_paths.h"

#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes::renderer::assets {

class AssetManager;
class TextureAssetManager;

enum class ReplaceableKind : u8 {
    None = 0,
    TeamColor = 1,
    TeamGlow = 2,
};

class ReplaceableTextureManager {
public:
    ReplaceableTextureManager(gfx::IGFXDevice& gfx, TextureAssetManager& textures);
    ~ReplaceableTextureManager();

    ReplaceableTextureManager(const ReplaceableTextureManager&) = delete;
    ReplaceableTextureManager& operator=(const ReplaceableTextureManager&) = delete;

    void SetContentProvider(io::IContentProvider* p);

    // How an actor's scene shows its model, asked when its files are looked up;
    // the model's path and name are the slot's own.
    void SetSceneQuery(std::function<io::ReplaceableScene(const model::Actor&)> query) {
        sceneOf_ = std::move(query);
    }

    // Moves on every file-backed replaceable whose file turned out missing (an
    // HD diffuse of an SD tree, say) to the one that stands in for it, then
    // re-bakes every registered actor whose Actor::teamColorDirty bit is set,
    // clearing the bit. Hosts mutate team color via Actor::SetTeamColor (or
    // by writing teamColor + teamColorDirty directly); the renderer calls
    // this once per frame so the texture pixels catch up. Children inherit
    // their parent's color at spawn time; if the parent's color changes
    // after children exist, callers must mark children dirty explicitly
    // (this method does NOT walk parent→children relationships).
    void RebakeDirtyActors();

    // Reads every texture again that the tileset decides: these, and any other
    // of @p assets a tileset has its own copy of.
    void SetTileset(io::Tileset ts, AssetManager& assets);

    // Looks every file-backed replaceable (ids 11 and up) up again: when the
    // tables or the files came after the actor, or its scene's say changed.
    void RereadFiles();

    /// The files a StarCraft II map answers its materials with (io::Sc2MapTexture);
    /// one that is empty or missing is the stand-in's.
    void SetMapTextures(const io::Sc2MapTextures& textures);

    bool ConsumeDirty() {
        return dirty_.exchange(false);
    }

    void RegisterModelSlot(model::Actor& mi, const model::TextureData& texture);

    void UnregisterModel(model::Actor& mi);

    // Per-color swatch textures. The render paths pass the owning actor's
    // team color; this manager maintains a small color->texture cache so
    // multiple actors with the same color share one 1x1 texture.
    gfx::TextureHandle GetHdSwatchTextureFor(u32 rgba);
    gfx::TextureHandle GetSdTeamColorTextureFor(u32 rgba);
    gfx::TextureHandle GetSdTeamGlowTextureFor(u32 rgba);

    void Shutdown();

    struct DebugCounts {
        usize models = 0;
        usize slots = 0;
    };
    DebugCounts DebugSnapshot() const noexcept {
        DebugCounts c;
        c.models = slots_.size();
        for (auto& [id, e] : slots_)
            c.slots += e.slots.size();
        return c;
    }

private:
    gfx::IGFXDevice& gfx_;
    TextureAssetManager& textures_;

    std::atomic<bool> dirty_{false};

    // Color-keyed caches. One 1x1 texture per unique team color; small N.
    std::unordered_map<u32, gfx::TextureHandle> hdSwatchByColor_;
    std::unordered_map<u32, gfx::TextureHandle> sdTeamColorByColor_;
    std::unordered_map<u32, gfx::TextureHandle> sdTeamGlowByColor_;

    struct Slot {
        i32 textureId = 0;
        i32 replaceableId = 0;
        u32 wrapFlags = 0x3;
        // For the file-backed ones: how the file is looked up, what may be it,
        // best first, and which of those is bound. Settled once that one is in,
        // or none was.
        io::ReplaceableUse use;
        std::vector<std::string> files;
        usize file = 0;
        bool settled = true;

        bool FileBacked() const {
            return replaceableId >= 11;
        }
    };
    // Keyed on (scene, handle), not on Actor* — a heap pointer's value is an
    // allocator artifact, so both the map's iteration order and (with a hashed
    // container) its bucket layout varied run to run. Not on the handle alone:
    // handles count from 1 in every scene, and a preview cell's actor would
    // take the document actor's entry. The pointer rides along in the value
    // because the bake paths need the actor itself.
    struct ActorSlots {
        model::Actor* actor = nullptr;
        std::vector<Slot> slots;
    };
    static u64 KeyOf(const model::Actor& actor) {
        return (static_cast<u64>(actor.scene) << 32) | actor.handle;
    }
    std::map<u64, ActorSlots> slots_;

    io::IContentProvider* contentProvider_ = nullptr;
    std::function<io::ReplaceableScene(const model::Actor&)> sceneOf_;
    io::Sc2MapTextures mapTextures_ = io::Sc2StandInTextures();
    // Slots with a file on its way: 0 leaves RebakeDirtyActors nothing to walk.
    usize unsettled_ = 0;

    void BakeSlot(model::Actor& mi, const Slot& slot);
    void LookUpFiles(const model::Actor& mi, Slot& slot);
    // Stages the slot's current file, or its flat stand-in past the last one.
    void StageFile(model::Actor& mi, Slot& slot);
    void StepMissingFiles();
};

} // namespace whiteout::flakes::renderer::assets
