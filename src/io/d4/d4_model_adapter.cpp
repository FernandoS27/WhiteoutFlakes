#include "io/d4/d4_model_adapter.h"

#include "io/d4/d4_animation.h"
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_particle_adapter.h"
#include "io/d4/d4_paths.h"
#include "io/d4/d4_player.h"
#include "io/d4/d4_texture.h"
#include "renderer/effects/d4_effect_light.h"
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/particle/d4/d4_rope.h"
#include "renderer/particle/d4/d4_trail.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_retail_programs.h"
#include "renderer/profiles/diablo4/d4_tree_wind.h"
#include "whiteout/flakes/content_provider.h"
#if WDX_HAS_PHYSICS
#include "renderer/profiles/diablo4/d4_cloth.h"
#include "renderer/profiles/diablo4/d4_physics.h"
#include "renderer/profiles/diablo4/d4_persona.h"
#endif

#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/animation.h>
#include <whiteout/sno/d4/appearance.h>
#include <whiteout/sno/d4/effect.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/material.h>
#include <whiteout/sno/d4/particle.h>
#include <whiteout/sno/d4/player.h>
#include <whiteout/sno/d4/shader.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <unordered_map>

namespace whiteout::flakes::io {

namespace d4 = ::whiteout::sno::d4;
using renderer::model::FrameState;
using renderer::model::MeshData;
using renderer::model::SequenceInfo;
using renderer::model::SkeletonData;
using renderer::model::SkinWeightData;
using renderer::model::TextureData;
using renderer::model::VertexAttribute;
using renderer::model::VertexSemantic;

namespace {

/// SubObjectAppearance dwFlags: drawn two-sided.
constexpr u32 kTwoSided = 0x2u;

struct D4Vertex {
    Vector3f position;
    Vector3f normal;
    Vector2f uv;
    Vector4f tangent; // .w the bitangent sign
    Vector2f uv1;
    std::array<u8, 4> color; // COLOR0, which the VFX programs read
};
static_assert(sizeof(D4Vertex) == 60, "DescribeD4Vertex offsets assume a 60-byte record");

void Grow(::whiteout::flakes::ModelBounds& b, const Vector3f& q) {
    if (!b.valid) {
        b.min = b.max = q;
        b.valid = true;
        return;
    }
    b.min = {std::min(b.min.x, q.x), std::min(b.min.y, q.y), std::min(b.min.z, q.z)};
    b.max = {std::max(b.max.x, q.x), std::max(b.max.y, q.y), std::max(b.max.z, q.z)};
}

Vector3f Normalized(const Vector3f& v, const Vector3f& fallback) {
    const f32 l2 = v.x * v.x + v.y * v.y + v.z * v.z;
    if (l2 < 1e-12f)
        return fallback;
    const f32 inv = 1.0f / std::sqrt(l2);
    return {v.x * inv, v.y * inv, v.z * inv};
}

std::string LowerExtension(std::string_view path) {
    const std::size_t dot = path.rfind('.');
    std::string ext(dot == std::string_view::npos ? std::string_view{} : path.substr(dot + 1));
    for (char& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

const d4::VertexBuffer* VertexBufferOf(const d4::Chunk& chunk, const d4::SubObject& so) {
    return so.vertexBuffer >= 0 && static_cast<usize>(so.vertexBuffer) < chunk.vertexBuffers.size()
               ? &chunk.vertexBuffers[static_cast<usize>(so.vertexBuffer)]
               : nullptr;
}

const d4::IndexBuffer* IndexBufferOf(const d4::Chunk& chunk, const d4::SubObject& so) {
    return so.indexBuffer >= 0 && static_cast<usize>(so.indexBuffer) < chunk.indexBuffers.size()
               ? &chunk.indexBuffers[static_cast<usize>(so.indexBuffer)]
               : nullptr;
}

// A flipbook's frames are in its texture's meta, read here as the Game's own
// files are.
std::function<std::optional<D4TextureFrames>(i32)> FramesOf(const d4::Game& game, IContentProvider* provider) {
    return [&game, provider](i32 texture) -> std::optional<D4TextureFrames> {
        const sno::TocEntry* toc = provider ? game.find(texture) : nullptr;
        const auto meta = toc ? d4::Game::path(sno::SnoGroup::Texture, toc->name) : std::nullopt;
        const auto bytes = meta ? provider->ReadFile(*meta) : std::nullopt;
        return bytes ? ReadD4TextureFrames(game.reader(), *bytes) : std::nullopt;
    };
}

} // namespace

std::vector<VertexAttribute> DescribeD4Vertex() {
    return {
        {VertexSemantic::Position, 0, gfx::Format::R32G32B32_FLOAT, 0},
        {VertexSemantic::Normal, 0, gfx::Format::R32G32B32_FLOAT, 12},
        {VertexSemantic::TexCoord, 0, gfx::Format::R32G32_FLOAT, 24},
        {VertexSemantic::Tangent, 0, gfx::Format::R32G32B32A32_FLOAT, 32},
        {VertexSemantic::TexCoord, 1, gfx::Format::R32G32_FLOAT, 48},
        {VertexSemantic::Color, 0, gfx::Format::R8G8B8A8_UNORM, 56},
    };
}

bool LooksLikeD4(std::span<const u8> bytes) {
    if (bytes.size() < 8)
        return false;
    u32 magic = 0, word = 0;
    std::memcpy(&magic, bytes.data(), 4);
    std::memcpy(&word, bytes.data() + 4, 4);
    return magic == 0xDEADBEEFu && (word == 0 || word > 0xFFFFu);
}

std::shared_ptr<D4ModelAdapter> D4ModelAdapter::Load(const ContentRef& ref, D4AssetCache& cache) {
    return Load(ref, cache, nullptr);
}

std::shared_ptr<D4ModelAdapter> D4ModelAdapter::Load(const ContentRef& ref, D4AssetCache& cache,
                                                     const D4PlayerDesc* outfit, bool restOnly) {
    if (!ref.IsPath())
        return nullptr;
    // A file on disk shadows the install's, as do the ones beside it.
    const std::shared_ptr<const d4::Game> game = D4IsCascPath(ref.path) ? cache.SharedGame() : cache.LooseGame();
    if (!game)
        return nullptr;
    // A storage path names its group by folder; a loose file by its extension.
    sno::SnoGroup group = D4GroupOfPath(ref.path);
    if (group == sno::SnoGroup::None) {
        const std::string ext = LowerExtension(ref.path);
        group = ext == "acr"   ? sno::SnoGroup::Actor
                : ext == "app" ? sno::SnoGroup::Appearance
                : ext == "ani" ? sno::SnoGroup::Animation
                : ext == "prt" ? sno::SnoGroup::Particle
                : ext == "efg" ? sno::SnoGroup::EffectGroup
                               : sno::SnoGroup::None;
    }
    if (group != sno::SnoGroup::Actor && group != sno::SnoGroup::Appearance && group != sno::SnoGroup::Animation &&
        group != sno::SnoGroup::Particle && group != sno::SnoGroup::EffectGroup) {
        std::fprintf(stderr, "[d4] '%s' is not an actor, an appearance, an animation, an effect or a particle system\n",
                     ref.Describe().c_str());
        return nullptr;
    }
    const std::string name = D4NameOfPath(ref.path);
    const sno::TocEntry* entry = game->find(group, name);
    if (!entry) {
        std::fprintf(stderr, "[d4] '%s' is not in the CoreTOC\n", ref.Describe().c_str());
        return nullptr;
    }
    return LoadEntry(game, group, *entry, cache, ref.Describe(), 0, outfit, std::nullopt, restOnly);
}

std::shared_ptr<D4ModelAdapter> D4ModelAdapter::LoadActor(const std::shared_ptr<const d4::Game>& game, i32 snoId,
                                                          D4AssetCache& cache, const D4PlayerDesc& outfit) {
    const sno::TocEntry* entry = game && snoId >= 0 ? game->find(snoId) : nullptr;
    if (!entry || entry->group != sno::SnoGroup::Actor)
        return nullptr;
    return LoadEntry(game, entry->group, *entry, cache, std::string(entry->name), 0, &outfit);
}

std::shared_ptr<D4ModelAdapter> D4ModelAdapter::LoadBySno(i32 snoId, D4AssetCache& cache, u32 lookHash,
                                                          std::optional<u32> state) {
    return LoadPayload(cache.SharedGame(), {snoId, lookHash, state}, cache);
}

std::shared_ptr<D4ModelAdapter> D4ModelAdapter::LoadPayload(const std::shared_ptr<const d4::Game>& game,
                                                            const ActorPayload& payload, D4AssetCache& cache) {
    const sno::TocEntry* entry = game && payload.snoId >= 0 ? game->find(payload.snoId) : nullptr;
    if (!entry || (entry->group != sno::SnoGroup::Actor && entry->group != sno::SnoGroup::Appearance))
        return nullptr;
    return LoadEntry(game, entry->group, *entry, cache, std::string(entry->name), payload.lookHash, nullptr, payload.state);
}

std::shared_ptr<D4ModelAdapter> D4ModelAdapter::LoadEntry(const std::shared_ptr<const d4::Game>& shared,
                                                          sno::SnoGroup group, const sno::TocEntry& entry,
                                                          D4AssetCache& cache, const std::string& what,
                                                          u32 lookOverride, const D4PlayerDesc* outfit,
                                                          std::optional<u32> state, bool restOnly) {
    const d4::Game& game = *shared;
    std::vector<std::string> issues;
    if (group == sno::SnoGroup::Particle || group == sno::SnoGroup::EffectGroup) {
        // Opened alone: no geometry, the system or the effect at the origin (plan §2.7).
        auto adapter = std::make_shared<D4ModelAdapter>(game, d4::Appearance{}, 0, 0, cache.Provider());
        adapter->game_ = shared;
        if (group == sno::SnoGroup::Particle ? adapter->AddParticleSystem(game, entry.snoId, cache.Provider(), what) < 0
                                             : !adapter->PlayEffectAlone(game, entry.snoId, cache.Provider(), what))
            return nullptr;
        adapter->particlesAlone_ = true;
        // Its material's programs too, as an actor's systems: the module draws by them.
        if (cache.GamePrograms()) {
            adapter->BuildGamePrograms(game, cache.Provider(), what);
            adapter->gameLights_ = cache.GameLights();
        }
        return adapter;
    }
    i32 appearanceId = entry.snoId;
    u32 lookHash = 0;
    i32 variant = 0;
    std::optional<d4::Actor> actor;
    if (group == sno::SnoGroup::Actor) {
        actor = game.actor(entry.snoId, &issues);
        if (!actor) {
            for (const std::string& issue : issues)
                std::fprintf(stderr, "[d4] %s\n", issue.c_str());
            return nullptr;
        }
        appearanceId = actor->appearance;
        lookHash = actor->defaultLook;
        variant = actor->variantType;
        // `ActorGfx_HandleEvent_q`: the default look takes the actor's default state.
        if (!state)
            state = actor->defaultShaderMapOverride;
    } else if (group == sno::SnoGroup::Animation) {
        // A bare clip plays on the appearance it was made for.
        const auto anim = game.animation(entry.snoId, &issues);
        if (!anim || anim->appearance < 0) {
            for (const std::string& issue : issues)
                std::fprintf(stderr, "[d4] %s\n", issue.c_str());
            std::fprintf(stderr, "[d4] '%s' names no appearance\n", what.c_str());
            return nullptr;
        }
        appearanceId = anim->appearance;
    }
    std::shared_ptr<D4ModelAdapter> adapter;
    std::shared_ptr<const D4PlayerDesc> worn;
    if (actor && (IsD4Dressed(*actor) || IsD4Npc(*actor))) {
        // A player or a mount by the outfit's rules, an NPC by its look: its
        // parts on one skeleton.
        std::optional<D4Assembly> assembly;
        if (outfit)
            worn = std::make_shared<const D4PlayerDesc>(*outfit);
        if (IsD4Dressed(*actor)) {
            if (!worn)
                worn = std::make_shared<const D4PlayerDesc>(D4PlayerDesc::Bare(game, *actor));
            assembly = AssembleD4Player(game, *actor, *worn, &issues);
        } else {
            if (!worn)
                worn = std::make_shared<const D4PlayerDesc>();
            assembly = AssembleD4Npc(game, *actor, worn->npcLook, &issues);
        }
        for (const std::string& issue : issues)
            std::fprintf(stderr, "[d4] '%s': %s\n", what.c_str(), issue.c_str());
        if (!assembly)
            return nullptr;
        for (const std::string& m : assembly->missing)
            std::fprintf(stderr, "[d4] '%s' is missing component(s) for %s\n", what.c_str(), m.c_str());
        adapter = std::make_shared<D4ModelAdapter>(game, std::move(*assembly), variant, cache.Provider(),
                                                   state.value_or(0xFFFFFFFFu));
    } else {
        auto appearance = game.appearance(appearanceId, &issues);
        for (const std::string& issue : issues)
            std::fprintf(stderr, "[d4] '%s': %s\n", what.c_str(), issue.c_str());
        if (!appearance)
            return nullptr;
        if (lookOverride != 0)
            lookHash = lookOverride;
        const size_t look = lookHash ? appearance->findLook(lookHash) : 0;
        adapter = std::make_shared<D4ModelAdapter>(game, std::move(*appearance), look, variant, cache.Provider(),
                                                   state.value_or(0xFFFFFFFFu));
    }
    adapter->game_ = shared;
    adapter->outfit_ = std::move(worn);
    if (adapter->Geosets().empty()) {
        std::fprintf(stderr, "[d4] '%s' has no sub-objects at LOD 0\n", what.c_str());
        return nullptr;
    }
    const d4::Skeleton& skeleton = adapter->Appearance().skeleton;
    if (actor) {
        adapter->actorId_ = actor->snoId;
        adapter->actorType_ = actor->type;
        adapter->gizmoType_ = actor->gizmoType;
        adapter->playerClass_ = actor->playerClass;
        adapter->gender_ = actor->gender;
        // A druid plays its form's sets (the human's unarmed ones by default).
        const auto weaponClass =
            IsD4Druid(*actor) ? std::optional<i32>(D4FormWeaponClass(adapter->form_)) : std::nullopt;
        adapter->animation_ = D4Animation::ForActor(game, *actor, skeleton, weaponClass, restOnly);
        adapter->BuildEffects(game, *actor, cache.Provider(), what, restOnly);
    } else if (group == sno::SnoGroup::Animation)
        adapter->animation_ = D4Animation::ForClip(game, entry.snoId, skeleton);
    adapter->ResolvePhysics(game, actor ? &*actor : nullptr, what);
    if (cache.GamePrograms()) {
        adapter->BuildGamePrograms(game, cache.Provider(), what);
        adapter->gameLights_ = cache.GameLights();
    }
    if (actor && adapter->outfit_)
        adapter->SetPersona(*actor, *adapter->outfit_);
    return adapter;
}

void D4ModelAdapter::SetPersona(const d4::Actor& actor, const D4PlayerDesc& outfit) {
    persona_ = renderer::profiles::diablo4::BuildD4Persona(*game_, actor, outfit);
    bodyTextures_ = BodyTexturesOf(persona_.get());
}

D4ModelAdapter::BodyTextures
D4ModelAdapter::BodyTexturesOf(const renderer::profiles::diablo4::D4Persona* persona) const {
    BodyTextures out;
    if (!persona)
        return out;
    const auto pathOf = [&](i32 sno) {
        const sno::TocEntry* e = sno >= 0 ? game_->find(sno) : nullptr;
        return e ? d4::Game::path(sno::SnoGroup::Texture, e->name) : std::nullopt;
    };
    const auto add = [&](const std::string& path) {
        const auto at = std::find(out.paths.begin(), out.paths.end(), path);
        const auto index = static_cast<i32>(textures_.size() + static_cast<usize>(at - out.paths.begin()));
        if (at == out.paths.end())
            out.paths.push_back(path);
        return index;
    };
    for (usize t = 0; t < out.persona.size(); ++t)
        if (const auto path = pathOf(persona->textures[t]))
            out.persona[t] = add(*path);
    if (persona->skinBase <= 0)
        return out;
    for (const MaterialEntry& m : materials_) {
        const d4::MaterialTexture* own = m.material ? m.material->texture(1) : nullptr;
        const d4::MaterialTexture* other =
            own ? m.material->texture(renderer::profiles::diablo4::D4SkinBaseSlot(persona->skinBase)) : nullptr;
        const auto from = other ? pathOf(own->texture) : std::nullopt;
        const auto to = from ? pathOf(other->texture) : std::nullopt;
        if (!to || *to == *from)
            continue;
        const auto at = std::find_if(textures_.begin(), textures_.end(), [&](const Texture& t) { return t.path == *from; });
        const auto index = static_cast<i32>(at - textures_.begin());
        const auto same = [&](const std::pair<i32, i32>& s) { return s.first == index; };
        if (at != textures_.end() && std::none_of(out.skin.begin(), out.skin.end(), same))
            out.skin.emplace_back(index, add(*to));
    }
    return out;
}

std::vector<std::string> D4ModelAdapter::BodyTexturePaths(const D4PlayerDesc& outfit) const {
    const auto actor = game_ ? game_->actor(actorId_) : std::nullopt;
    return actor ? BodyTexturesOf(renderer::profiles::diablo4::BuildD4Persona(*game_, *actor, outfit).get()).paths
                 : std::vector<std::string>{};
}

void D4ModelAdapter::SetColours(const D4PlayerDesc& outfit) {
    if (!game_ || !outfit_)
        return;
    outfit_ = std::make_shared<const D4PlayerDesc>(outfit);
    for (Geoset& g : geosets_)
        if (g.slot >= 0 && static_cast<usize>(g.slot) < outfit.slots.size())
            g.dye = DyeIndex(*game_, outfit.slots[static_cast<usize>(g.slot)].dye);
    if (const auto actor = game_->actor(actorId_))
        SetPersona(*actor, outfit);
}

D4ModelAdapter::D4ModelAdapter(const d4::Game& game, d4::Appearance appearance, size_t look, i32 variant,
                               IContentProvider* provider, u32 state)
    : appearance_(std::make_unique<const d4::Appearance>(std::move(appearance))), look_(look) {
    SetShaderMapState(game, state);
    partIds_.push_back(appearance_->snoId);
    partBones_.resize(1);
    BuildNodes();
    BuildGeosets(game, variant, provider);
}

D4ModelAdapter::D4ModelAdapter(const d4::Game& game, D4Assembly assembly, i32 /*variant*/, IContentProvider* provider,
                               u32 state)
    : dressed_(true), form_(assembly.form) {
    SetShaderMapState(game, state);
    MergeSkeletons(assembly);
    look_ = assembly.parts[0].look;
    for (usize p = 0; p < assembly.parts.size(); ++p) {
        partIds_.push_back(assembly.parts[p].snoId);
        auto a = std::make_unique<const d4::Appearance>(std::move(assembly.parts[p].appearance));
        if (p == 0)
            appearance_ = std::move(a);
        else
            parts_.push_back(std::move(a));
    }
    missing_ = std::move(assembly.missing);
    emptySlots_ = std::move(assembly.empty);
    BuildNodes();
    for (const D4Assembly::Attachment& at : assembly.attachments) {
        Attachment a{at.actor};
        if (!Hardpoint(at.hardpoint, a.node, a.offset)) {
            std::fprintf(stderr, "[d4] the body has no hardpoint %08x for item actor %d\n", at.hardpoint, at.actor);
            continue;
        }
        // Each offset moves the hardpoint inside its own frame: HP·offset.
        for (const d4::Prs& o : at.offsets)
            a.offset = D4PrsMatrix(o) * a.offset;
        a.arm = at.arm;
        attachments_.push_back(a);
    }
    // The assembly chose each piece's material (its variant's included).
    for (const D4Assembly::Piece& piece : assembly.pieces) {
        Geoset g{.part = piece.part, .chunk = piece.chunk, .subObject = piece.subObject};
        g.material = piece.material >= 0 ? MaterialIndex(game, piece.material, provider) : -1;
        g.effectGroup = piece.effectGroup;
        g.dye = DyeIndex(game, piece.dye);
        g.slot = piece.slot;
        g.cloth = piece.cloth;
        g.twoSided = (piece.lookFlags & kTwoSided) != 0;
        geosets_.push_back(g);
    }
}

D4ModelAdapter::~D4ModelAdapter() = default;

void D4ModelAdapter::SetShaderMapState(const d4::Game& game, u32 state) {
    shaderMapState_ = state;
    if (state == 0xFFFFFFFFu)
        return;
    std::vector<std::string> issues;
    shaderMapStates_ = d4::readShaderMapOverrides(game, &issues);
    for (const std::string& issue : issues)
        std::fprintf(stderr, "[d4] %s\n", issue.c_str());
}

std::optional<u32> D4ModelAdapter::PayloadState(const D4EffectEvent& e) const {
    if (e.flags & 0x400000u)
        return shaderMapState_;
    if (e.shaderMapOverride != 0xFFFFFFFFu)
        return e.shaderMapOverride;
    return std::nullopt;
}

void D4ModelAdapter::MergeSkeletons(D4Assembly& assembly) {
    d4::Skeleton& merged = assembly.parts[0].appearance.skeleton;
    std::unordered_map<u32, i32> byHash;
    for (usize b = 0; b < merged.bones.size(); ++b)
        byHash.emplace(merged.bones[b].hash, static_cast<i32>(b));
    partBones_.assign(assembly.parts.size(), {});
    for (usize p = 1; p < assembly.parts.size(); ++p) {
        const d4::Skeleton& own = assembly.parts[p].appearance.skeleton;
        std::vector<i32>& map = partBones_[p];
        map.assign(own.bones.size(), -1);
        const usize first = merged.bones.size();
        for (usize b = 0; b < own.bones.size(); ++b) {
            // Its base bones are the body's (design §3.6); the rest are its own.
            if (static_cast<i32>(b) < own.baseBoneCount)
                if (const auto it = byHash.find(own.bones[b].hash); it != byHash.end()) {
                    map[b] = it->second;
                    continue;
                }
            map[b] = static_cast<i32>(merged.bones.size());
            merged.bones.push_back(own.bones[b]);
        }
        for (usize b = first; b < merged.bones.size(); ++b) {
            d4::Bone& bone = merged.bones[b];
            bone.parent = bone.parent >= 0 && static_cast<usize>(bone.parent) < map.size() ? map[bone.parent] : -1;
        }
    }
}

const d4::Appearance& D4ModelAdapter::PartAppearance(u32 part) const {
    return part == 0 || part > parts_.size() ? *appearance_ : *parts_[part - 1];
}

i32 D4ModelAdapter::NodeOf(u32 part, i32 bone) const {
    const d4::Appearance& a = PartAppearance(part);
    if (bone < 0 || static_cast<usize>(bone) >= a.skeleton.bones.size())
        return 0;
    if (part == 0 || part >= partBones_.size())
        return bone + 1;
    const i32 merged = partBones_[part][static_cast<usize>(bone)];
    return merged >= 0 ? merged + 1 : 0;
}

i32 D4ModelAdapter::DyeIndex(const d4::Game& game, i32 snoId) {
    if (snoId < 0)
        return -1;
    for (usize i = 0; i < dyes_.size(); ++i)
        if (dyes_[i].snoId == snoId)
            return static_cast<i32>(i);
    std::vector<std::string> issues;
    auto dye = game.dye(snoId, &issues);
    for (const std::string& issue : issues)
        std::fprintf(stderr, "[d4] dye %d: %s\n", snoId, issue.c_str());
    if (!dye)
        return -1;
    dyes_.push_back({snoId, std::make_shared<const d4::Dye>(std::move(*dye))});
    return static_cast<i32>(dyes_.size() - 1);
}

const d4::Dye* D4ModelAdapter::DyeOf(usize g) const {
    if (g >= geosets_.size() || geosets_[g].dye < 0)
        return nullptr;
    return dyes_[static_cast<usize>(geosets_[g].dye)].dye.get();
}

void D4ModelAdapter::BuildNodes() {
    const auto& bones = appearance_->skeleton.bones;
    inverseBind_.assign(1, Matrix44f::identity());
    restWorld_.assign(1, Matrix44f::identity());
    nodeParent_.assign(1, -1);
    for (const d4::Bone& bone : bones) {
        const Matrix44f inverse = D4PrsMatrix(bone.transformSkinningInv);
        inverseBind_.push_back(inverse);
        restWorld_.push_back(Matrix44f::inverse(inverse));
        nodeParent_.push_back(bone.parent + 1);
    }
}

i32 D4ModelAdapter::TextureFor(const d4::Game& game, i32 snoId) {
    if (snoId < 0)
        return -1;
    const sno::TocEntry* entry = game.find(snoId);
    if (!entry || entry->group != sno::SnoGroup::Texture)
        return -1;
    const auto path = d4::Game::path(sno::SnoGroup::Texture, entry->name);
    if (!path)
        return -1;
    for (usize i = 0; i < textures_.size(); ++i)
        if (textures_[i].path == *path)
            return static_cast<i32>(i);
    textures_.push_back({*path});
    return static_cast<i32>(textures_.size() - 1);
}

void D4ModelAdapter::BuildGeosets(const d4::Game& game, i32 variant, IContentProvider* provider) {
    for (usize c = 0; c < appearance_->chunks.size(); ++c) {
        const d4::Chunk& chunk = appearance_->chunks[c];
        if (chunk.lods.empty())
            continue;
        const auto& subObjects = chunk.lods[0].subObjects;
        for (usize s = 0; s < subObjects.size(); ++s) {
            const d4::SubObject& so = subObjects[s];
            Geoset geoset{.chunk = static_cast<u32>(c), .subObject = static_cast<u32>(s)};
            const d4::LookMaterial* lm = appearance_->lookMaterial(so, look_);
            const i32 materialId = lm && lm->visible() ? lm->materialFor(variant) : -1;
            if (materialId >= 0) {
                geoset.material = MaterialIndex(game, materialId, provider);
                geoset.effectGroup = lm->effectGroup;
            }
            // A cloth's own mesh, drawn or not: it moves the bones the shown
            // mesh is skinned to.
            if (lm) {
                geoset.cloth = lm->cloth;
                geoset.twoSided = (lm->flags & kTwoSided) != 0;
            }
            geosets_.push_back(geoset);
        }
    }
}

i32 D4ModelAdapter::MaterialIndex(const d4::Game& game, i32 materialId, IContentProvider* provider, bool particle) {
    const auto animate = [&](MaterialEntry& entry) {
        if (particle || entry.animRead || !entry.material)
            return;
        entry.animRead = true;
        entry.anim = BuildD4MaterialAnim(*entry.material, FramesOf(game, provider));
    };
    for (usize m = 0; m < materials_.size(); ++m)
        if (materials_[m].snoId == materialId) {
            animate(materials_[m]);
            return static_cast<i32>(m);
        }
    std::vector<std::string> issues;
    MaterialEntry entry;
    entry.snoId = materialId;
    if (const sno::TocEntry* toc = game.find(materialId))
        entry.name = toc->name;
    if (auto material = game.material(materialId, &issues)) {
        if (const sno::TocEntry* shm = game.find(material->shaderMap))
            entry.shaderMap = shm->name;
        entry.material = std::make_shared<const d4::Material>(std::move(*material));
    }
    for (const std::string& issue : issues)
        std::fprintf(stderr, "[d4] material '%s': %s\n", entry.name.c_str(), issue.c_str());
    animate(entry);
    BuildBlock(game, entry, provider);
    materials_.push_back(std::move(entry));
    return static_cast<i32>(materials_.size() - 1);
}

const D4ModelAdapter::MaterialEntry* D4ModelAdapter::MaterialOf(usize g) const {
    if (g >= geosets_.size() || geosets_[g].material < 0)
        return nullptr;
    return &materials_[static_cast<usize>(geosets_[g].material)];
}

i32 D4ModelAdapter::AddParticleSystem(const d4::Game& game, i32 snoId, IContentProvider* provider,
                                      const std::string& what) {
    if (const i32 have = ParticleIndex(snoId); have >= 0)
        return have;
    std::vector<std::string> issues;
    auto system = game.particleSystem(snoId, &issues);
    for (const std::string& issue : issues)
        std::fprintf(stderr, "[d4] '%s': %s\n", what.c_str(), issue.c_str());
    if (!system)
        return -1;
    ParticleEntry p;
    p.snoId = snoId;
    if (const sno::TocEntry* toc = game.find(snoId))
        p.name = toc->name;
    if (system->material >= 0)
        p.material = MaterialIndex(game, system->material, provider, true);
    std::optional<d4::Physics> physics;
    if (system->physics > 0) {
        std::vector<std::string> physicsIssues;
        physics = game.physics(system->physics, &physicsIssues);
        for (const std::string& issue : physicsIssues)
            std::fprintf(stderr, "[d4] '%s': %s\n", what.c_str(), issue.c_str());
    }
    auto desc = BuildD4EmitterDesc(*system, physics ? &*physics : nullptr);
    if (system->vectorField >= 0) {
        std::vector<std::string> fieldIssues;
        if (auto field = game.vectorField(system->vectorField, &fieldIssues))
            desc->vectorField = BuildD4VectorField(*field);
        for (const std::string& issue : fieldIssues)
            std::fprintf(stderr, "[d4] '%s': %s\n", what.c_str(), issue.c_str());
    }
    if (desc->Meshes() && system->actor >= 0) {
        if (const auto actor = game.actor(system->actor))
            AddD4MeshActor(*desc, *actor);
    }
    if (p.material >= 0) {
        const MaterialEntry& m = materials_[static_cast<usize>(p.material)];
        if (m.material) {
            AddD4TexAnims(*desc, *m.material, FramesOf(game, provider));
            desc->materialValues = BuildD4MaterialValues(*m.material);
        }
        desc->uvSlot = renderer::profiles::diablo4::D4MapSlot(m.block.family, 0);
    }
    p.desc = std::move(desc);
    p.system = std::make_shared<const d4::ParticleSystem>(std::move(*system));
    particles_.push_back(std::move(p));
    return static_cast<i32>(particles_.size() - 1);
}

void D4ModelAdapter::BuildEffects(const d4::Game& game, const d4::Actor& actor, IContentProvider* provider,
                                  const std::string& what, bool createOnly) {
    auto plan = std::make_shared<D4EffectPlan>();
    plan->actor.variant = actor.variantType;
    plan->actor.topology = actor.topology;
    // `sub_141743040`: a monster's weapons are its definition's.
    if (actor.type == 1)
        plan->actor.weapons = actor.monsterWeapons;
    createEvents_ = ResolveD4Message(game, *plan, actor.events, kD4MsgCreate);
    if (!createOnly)
        messageKeys_ = D4MessageKeys(actor);
    for (const i32 key : messageKeys_)
        if (key != kD4MsgCreate)
            messageEvents_[key] = ResolveD4Message(game, *plan, actor.events, key);
    if (animation_)
        for (const d4::Permutation* p : animation_->AllPermutations())
            if (p->effectGroup >= 0)
                AddD4EffectGroup(game, *plan, p->effectGroup);
    for (const Geoset& g : geosets_) {
        if (g.material < 0 || g.effectGroup < 0)
            continue;
        const i32 index = AddD4EffectGroup(game, *plan, g.effectGroup);
        if (index >= 0 && std::find(lookGroups_.begin(), lookGroups_.end(), index) == lookGroups_.end())
            lookGroups_.push_back(index);
    }
    ReadEffects(game, std::move(plan), provider, what);
}

bool D4ModelAdapter::PlayEffectAlone(const d4::Game& game, i32 effectGroup, IContentProvider* provider,
                                     const std::string& what) {
    auto plan = std::make_shared<D4EffectPlan>();
    D4EffectEvent play;
    play.kind = D4EffectKind::Group;
    play.sno = effectGroup;
    play.group = AddD4EffectGroup(game, *plan, effectGroup);
    if (play.group < 0)
        return false;
    createEvents_.push_back(std::move(play));
    ReadEffects(game, std::move(plan), provider, what);
    return true;
}

void D4ModelAdapter::ReadEffects(const d4::Game& game, std::shared_ptr<D4EffectPlan> plan, IContentProvider* provider,
                                 const std::string& what) {
    // Read now, with the model, so playing one never reads a file.
    std::vector<D4EffectEvent> roots = createEvents_;
    for (const auto& [key, events] : messageEvents_)
        roots.insert(roots.end(), events.begin(), events.end());
    for (i32 sno : D4PlanObjects(*plan, roots, D4EffectKind::Particle))
        AddParticleSystem(game, sno, provider, what);
    for (i32 sno : D4PlanObjects(*plan, roots, D4EffectKind::Light)) {
        std::vector<std::string> issues;
        if (const auto light = game.light(sno, &issues))
            lights_.emplace_back(sno, BuildD4LightDesc(*light));
        for (const std::string& issue : issues)
            std::fprintf(stderr, "[d4] '%s': %s\n", what.c_str(), issue.c_str());
    }
    for (i32 id : D4PlanObjects(*plan, roots, D4EffectKind::Trail)) {
        std::vector<std::string> issues;
        if (const auto trail = game.trail(id, &issues)) {
            TrailEntry t;
            t.snoId = id;
            if (const sno::TocEntry* toc = game.find(id))
                t.name = toc->name;
            if (trail->material >= 0)
                t.material = MaterialIndex(game, trail->material, provider);
            auto desc = BuildD4TrailDesc(*trail);
            desc->name = t.name;
            if (t.material >= 0)
                desc->materialAnim = materials_[static_cast<usize>(t.material)].anim;
            t.desc = std::move(desc);
            trails_.push_back(std::move(t));
        }
        for (const std::string& issue : issues)
            std::fprintf(stderr, "[d4] '%s': %s\n", what.c_str(), issue.c_str());
    }
    for (i32 id : D4PlanObjects(*plan, roots, D4EffectKind::Rope)) {
        std::vector<std::string> issues;
        if (const auto rope = game.rope(id, &issues)) {
            RopeEntry r;
            r.snoId = id;
            if (const sno::TocEntry* toc = game.find(id))
                r.name = toc->name;
            if (rope->material >= 0)
                r.material = MaterialIndex(game, rope->material, provider);
            // A `.phy` hangs it on a Verlet chain; without one it is laid out.
            std::optional<d4::Physics> physics;
            if (rope->physics > 0)
                physics = game.physics(rope->physics, &issues);
            auto desc = BuildD4RopeDesc(*rope, physics ? &*physics : nullptr);
            desc->name = r.name;
            if (r.material >= 0)
                desc->materialAnim = materials_[static_cast<usize>(r.material)].anim;
            r.desc = std::move(desc);
            ropes_.push_back(std::move(r));
        }
        for (const std::string& issue : issues)
            std::fprintf(stderr, "[d4] '%s': %s\n", what.c_str(), issue.c_str());
    }
    // Actors are read when they are made, as children (the loader's cache).
    const auto takeActors = [&](const std::vector<D4EffectEvent>& events) {
        for (const D4EffectEvent& e : events)
            if (e.kind == D4EffectKind::Actor && e.sno >= 0)
                actorPayloads_.push_back({e.sno, e.lookHash, PayloadState(e)});
    };
    takeActors(roots);
    for (const D4EffectGroupPlan& g : plan->groups) {
        for (const D4EffectItem& it : g.items)
            takeActors(it.events);
        takeActors(g.fallback.events);
    }
    std::sort(actorPayloads_.begin(), actorPayloads_.end());
    actorPayloads_.erase(std::unique(actorPayloads_.begin(), actorPayloads_.end()), actorPayloads_.end());
    effects_ = std::move(plan);
    BuildSurfaceMesh();
}

void D4ModelAdapter::BuildSurfaceMesh() {
    namespace rp = renderer::particle;
    if (std::none_of(particles_.begin(), particles_.end(), [](const ParticleEntry& p) {
            return p.desc->shape.kind == rp::d4::ShapeKind::SubObject;
        }))
        return;
    auto mesh = std::make_shared<rp::EmitMesh>();
    const bool skinned = !appearance_->skeleton.bones.empty();
    for (u32 part = 0; part <= parts_.size(); ++part) {
        const d4::Appearance& app = PartAppearance(part);
        // `sub_1407DBCC0` finds a name in any chunk, and the sampler
        // (`ParticleEmitter_SampleSubObjectSurface`) takes its number to the first.
        for (const d4::Chunk& chunk : app.chunks)
            if (!chunk.lods.empty())
                for (usize i = 0; i < chunk.lods[0].subObjects.size(); ++i)
                    mesh->names.push_back(
                        {chunk.lods[0].subObjects[i].hash, static_cast<i32>(part), static_cast<i32>(i)});
        rp::EmitMesh::Part& on = mesh->parts.emplace_back();
        on.firstSub = static_cast<u32>(mesh->subs.size());
        if (app.chunks.empty() || app.chunks[0].lods.empty())
            continue;
        const d4::Chunk& chunk = app.chunks[0];
        for (const d4::SubObject& so : chunk.lods[0].subObjects) {
            rp::EmitMesh::SubMesh& sub = mesh->subs.emplace_back();
            sub.firstTri = static_cast<u32>(mesh->tris.size() / 3);
            const d4::VertexBuffer* vb = VertexBufferOf(chunk, so);
            const d4::IndexBuffer* ib = IndexBufferOf(chunk, so);
            for (const d4::Segment& seg : so.segments) {
                const auto v =
                    vb && ib ? d4::decodeVertices(*vb, seg.firstVertex, seg.vertexCount) : std::nullopt;
                if (!v)
                    continue;
                const u32 base = static_cast<u32>(mesh->rest.size());
                for (usize at = seg.indexOffset; at + 2 < std::min<usize>(usize{seg.indexOffset} + seg.indexCount,
                                                                          ib->indices.size());
                     at += 3) {
                    const u32 tri[3] = {ib->indices[at], ib->indices[at + 1], ib->indices[at + 2]};
                    if (std::max({tri[0], tri[1], tri[2]}) < seg.vertexCount)
                        for (const u32 i : tri)
                            mesh->tris.push_back(base + i);
                }
                mesh->rest.insert(mesh->rest.end(), v->positions.begin(), v->positions.begin() + seg.vertexCount);
                if (!skinned)
                    continue;
                for (u32 i = 0; i < seg.vertexCount; ++i) {
                    // Raw, as `sub_14134EBD0` reads them; a vertex without any,
                    // or a segment without a palette, stands on the first bone.
                    auto& nodes = mesh->bones.emplace_back();
                    auto& weights = mesh->weights.emplace_back();
                    const bool blended = i < v->blendIndices.size() && i < v->blendWeights.size();
                    for (usize lane = 0; lane < rp::kEmitMeshBones; ++lane) {
                        const usize idx = blended ? v->blendIndices[i][lane] : 0;
                        nodes[lane] = !blended || seg.boneIds.empty() ? NodeOf(0, 0)
                                      : idx < seg.boneIds.size() && seg.boneIds[idx] >= 0
                                          ? NodeOf(part, seg.boneIds[idx])
                                          : -1;
                        weights[lane] = blended ? v->blendWeights[i][lane] / 255.0f : 0.0f;
                    }
                }
            }
            sub.triCount = static_cast<u32>(mesh->tris.size() / 3) - sub.firstTri;
        }
        on.subCount = static_cast<u32>(mesh->subs.size()) - on.firstSub;
    }
    rp::d4::BuildSurfaceAreas(*mesh);
    surfaceMesh_ = std::move(mesh);
}

f32 D4ModelAdapter::OutroSeconds() const {
    // The actor's first tick takes the longest outro of its draws' materials
    // (`sub_140795040`, +548); its outro counts up to it, then deletes it.
    f32 out = 0.0f;
    for (usize g = 0; g < geosets_.size(); ++g)
        if (const MaterialEntry* m = MaterialOf(g); m && m->material)
            out = std::max(out, m->material->outroDuration);
    return out;
}

D4ModelAdapter::ClipEffect D4ModelAdapter::ClipEffectOf(i32 sequence) const {
    ClipEffect out;
    const d4::Permutation* p = animation_ ? animation_->Played(sequence) : nullptr;
    if (!p || !effects_ || p->effectGroup < 0)
        return out;
    out.group = effects_->GroupOf(p->effectGroup);
    out.link = p->hardpointLink.hash;
    out.duration = p->duration();
    out.speed = animation_->PlaySpeed(sequence);
    return out;
}

i32 D4ModelAdapter::ParticleIndex(i32 snoId) const {
    for (usize i = 0; i < particles_.size(); ++i)
        if (particles_[i].snoId == snoId)
            return static_cast<i32>(i);
    return -1;
}

const std::vector<D4EffectEvent>* D4ModelAdapter::MessageEvents(i32 key) const {
    const auto it = messageEvents_.find(key);
    return it == messageEvents_.end() ? nullptr : &it->second;
}

std::shared_ptr<const renderer::effects::D4LightDesc> D4ModelAdapter::LightDesc(i32 snoId) const {
    for (const auto& [sno, desc] : lights_)
        if (sno == snoId)
            return desc;
    return nullptr;
}

const D4ModelAdapter::TrailEntry* D4ModelAdapter::FindTrail(i32 snoId) const {
    for (const TrailEntry& t : trails_)
        if (t.snoId == snoId)
            return &t;
    return nullptr;
}

const D4ModelAdapter::RopeEntry* D4ModelAdapter::FindRope(i32 snoId) const {
    for (const RopeEntry& r : ropes_)
        if (r.snoId == snoId)
            return &r;
    return nullptr;
}

void D4ModelAdapter::AttachPoint(u32 link, i32& node, Matrix44f& offset) const {
    const i32 gizmo = GizmoType();
    const bool loose = gizmo == 23 || gizmo == 48;
    if (loose ? (link != 0 && Hardpoint(link, node, offset)) || Hardpoint(kD4HardpointChest, node, offset)
              : Hardpoint(link != 0 ? link : kD4HardpointDefault, node, offset))
        return;
    node = -1;
    offset = Matrix44f::identity();
}

bool D4ModelAdapter::Hardpoint(u32 hash, i32& node, Matrix44f& offset) const {
    // `Appearance_FindHardpoint`: by hash; the frame is the bind's, carried by
    // its bone as BoneWorld·transformInv[bone]·hp.transform (bone -1 the root).
    const d4::Skeleton& sk = appearance_->skeleton;
    const d4::Hardpoint* hp = sk.findHardpoint(hash);
    if (!hp)
        return false;
    offset = D4PrsMatrix(hp->transform);
    node = 0;
    if (hp->bone >= 0 && static_cast<usize>(hp->bone) < sk.bones.size()) {
        offset = offset * D4PrsMatrix(sk.bones[static_cast<usize>(hp->bone)].transformInv);
        node = hp->bone + 1;
    }
    return true;
}

std::optional<Vector3f> D4ModelAdapter::HardpointRest(u32 hash) const {
    const d4::Hardpoint* hp = appearance_->skeleton.findHardpoint(hash);
    if (!hp)
        return std::nullopt;
    const Matrix44f m = D4PrsMatrix(hp->transform);
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

void D4ModelAdapter::BuildBlock(const d4::Game& game, MaterialEntry& entry, IContentProvider* provider) {
    namespace d4p = renderer::profiles::diablo4;
    entry.textures.fill(-1);
    if (!entry.material)
        return;
    std::vector<std::string> issues;
    const auto map = game.shaderMap(entry.material->shaderMap, &issues);
    entry.shaderId = map ? map->medium : -1;
    auto shader = map ? game.shader(entry.shaderId, &issues) : std::nullopt;
    // The state's swap, where a G-buffer family draws the swapped shader with its
    // own program. A gsoft (layer 22), ghost, stealth or DoNotRender one keeps
    // the map's own [my call]: a viewer shows the material's look, not a state's overlay.
    if (const i32 swapped = map ? d4p::D4MediumShader(game, *map, shaderMapState_, shaderMapStates_) : -1;
        swapped != entry.shaderId) {
        auto to = game.shader(swapped, &issues);
        const sno::TocEntry* toc = to && !to->passes.empty() ? game.find(swapped) : nullptr;
        const d4p::D4Family f = toc ? d4p::D4FamilyOf(toc->name, to->passes[0], *entry.material, static_cast<u8>(form_))
                                    : d4p::D4Family::NotDrawn;
        if (f == d4p::D4Family::Actor || f == d4p::D4Family::Environment || f == d4p::D4Family::Layered) {
            entry.shaderId = swapped;
            shader = std::move(to);
        }
    }
    for (const std::string& issue : issues)
        std::fprintf(stderr, "[d4] material '%s': %s\n", entry.name.c_str(), issue.c_str());
    if (!shader || shader->passes.empty())
        return;
    if (const sno::TocEntry* toc = game.find(shader->snoId))
        entry.shader = toc->name;
    const d4p::D4Family family =
        d4p::D4FamilyOf(entry.shader, shader->passes[0], *entry.material, static_cast<u8>(form_));
    if (family != d4p::D4Family::NotDrawn)
        BuildPassBlock(game, entry, *shader, family, provider, entry);
}

void D4ModelAdapter::BuildPassBlock(const d4::Game& game, const MaterialEntry& entry, const d4::Shader& shader,
                                    renderer::profiles::diablo4::D4Family family, IContentProvider* provider,
                                    PassEntry& out) {
    namespace d4p = renderer::profiles::diablo4;
    const d4::ShaderPass& pass = shader.passes[out.pass];
    const d4::Aabb& box = appearance_->bounds;
    const Vector3f lo{box.center.x - box.extent.x, box.center.y - box.extent.y, box.center.z - box.extent.z};
    const Vector3f hi{box.center.x + box.extent.x, box.center.y + box.extent.y, box.center.z + box.extent.z};
    // Read here, on the loader's thread, as the Game's own files are: only for
    // the few materials past the bindings, and only a texture its meta says
    // is small.
    const auto solid = [&](i32 texture) -> std::optional<Vector4f> {
        const sno::TocEntry* toc = provider ? game.find(texture) : nullptr;
        const auto meta = toc ? d4::Game::path(sno::SnoGroup::Texture, toc->name) : std::nullopt;
        if (!meta)
            return std::nullopt;
        const auto bytes = provider->ReadFile(*meta);
        if (!bytes || !d4p::D4SolidCandidate(game.reader(), *bytes))
            return std::nullopt;
        const auto bundle = D4ReadTexture(*provider, *meta, *bytes);
        const auto decoded = bundle ? D4DecodeTexture(*bundle) : std::nullopt;
        return decoded ? d4p::D4SolidColor(*decoded) : std::nullopt;
    };
    const i32 depth = d4p::D4DepthPassOf(shader, out.pass);
    out.block = d4p::BuildD4MaterialBlock(family, *entry.material, pass,
                                          pass.perm(d4::permutationFlags(*entry.material, pass)), lo, hi, solid,
                                          depth >= 0 ? &shader.passes[static_cast<usize>(depth)] : nullptr);
    out.block.castsShadow = std::any_of(shader.passes.begin(), shader.passes.end(),
                                        [](const d4::ShaderPass& p) { return p.layer == 34; });
    for (u32 b = 0; b < d4p::kD4Bindings; ++b)
        out.textures[b] = TextureFor(game, out.block.textures[b]);
}

void D4ModelAdapter::ResolveGameTextures(const d4::Game& game, PassEntry& entry) {
    namespace d4p = renderer::profiles::diablo4;
    const auto resolve = [&](const std::vector<d4p::D4GameTexture>& kinds, std::vector<i32>& out) {
        out.clear();
        for (const d4p::D4GameTexture& t : kinds)
            out.push_back(t.kind == d4p::D4GameTexture::Kind::Sno ? TextureFor(game, t.sno) : -1);
    };
    resolve(entry.game->textures, entry.gameTextures);
    resolve(entry.game->vsTextures, entry.gameVsTextures);
    if (const auto& depth = entry.game->depthPass) {
        resolve(depth->textures, entry.gameDepthTextures);
        resolve(depth->vsTextures, entry.gameDepthVsTextures);
    }
}

void D4ModelAdapter::BuildGamePrograms(const d4::Game& game, IContentProvider* provider, const std::string& what) {
    namespace d4p = renderer::profiles::diablo4;
    const d4::Aabb& box = appearance_->bounds;
    const Vector3f lo{box.center.x - box.extent.x, box.center.y - box.extent.y, box.center.z - box.extent.z};
    const Vector3f hi{box.center.x + box.extent.x, box.center.y + box.extent.y, box.center.z + box.extent.z};
    // Only what a geoset, a particle, a trail or a rope draws.
    std::vector<bool> drawn(materials_.size());
    const auto draws = [&](i32 material) {
        if (material >= 0 && static_cast<usize>(material) < drawn.size())
            drawn[static_cast<usize>(material)] = true;
    };
    for (const Geoset& g : geosets_)
        draws(g.material);
    for (const ParticleEntry& p : particles_)
        draws(p.material);
    for (const TrailEntry& t : trails_)
        draws(t.material);
    for (const RopeEntry& r : ropes_)
        draws(r.material);
    for (usize m = 0; m < materials_.size(); ++m) {
        MaterialEntry& entry = materials_[m];
        if (!entry.material || !drawn[m])
            continue;
        std::string why;
        entry.game =
            d4p::BuildD4GameMaterial(game, *entry.material, entry.shaderId, 0, entry.block.family, lo, hi, &why);
        if (!why.empty())
            std::fprintf(stderr, "[d4] '%s': route B leaves material '%s' to route A: %s\n", what.c_str(),
                         entry.name.c_str(), why.c_str());
        if (entry.game)
            ResolveGameTextures(game, entry);
    }
    // The other passes the game always draws, read after every first one, whose
    // textures so keep their places in the list: a mesh's, and a trail's or
    // rope's, whose record is the same under each.
    std::vector<bool> meshes(materials_.size()), strips(materials_.size());
    const auto mark = [](std::vector<bool>& of, i32 material) {
        if (material >= 0 && static_cast<usize>(material) < of.size())
            of[static_cast<usize>(material)] = true;
    };
    for (const Geoset& g : geosets_)
        mark(meshes, g.material);
    for (const TrailEntry& t : trails_)
        mark(strips, t.material);
    for (const RopeEntry& r : ropes_)
        mark(strips, r.material);
    for (usize m = 0; m < materials_.size(); ++m) {
        MaterialEntry& entry = materials_[m];
        const auto shader = entry.material && (meshes[m] || strips[m]) ? game.shader(entry.shaderId) : std::nullopt;
        for (u32 p = 1; shader && p < shader->passes.size(); ++p) {
            const d4::ShaderPass& pass = shader->passes[p];
            const d4p::D4Family family =
                pass.shaderEffect >= 0
                    ? d4p::D4Family::NotDrawn
                    : d4p::D4FamilyOf(entry.shader, pass, *entry.material, static_cast<u8>(form_));
            PassEntry later;
            later.pass = p;
            later.game = d4p::BuildD4GameMaterial(game, *entry.material, entry.shaderId, p, family, lo, hi);
            const bool drawnSo = d4p::D4ReadsEffectRecord(family) ? strips[m] : meshes[m];
            if (!later.game || !drawnSo || !d4p::D4RetailCarries(later.game->vsProgram, later.game->psProgram))
                continue;
            BuildPassBlock(game, entry, *shader, family, provider, later);
            ResolveGameTextures(game, later);
            entry.later.push_back(std::move(later));
        }
    }

    // Each geoset's segments, counted as GetMeshes emits them, so their index
    // ranges and the bone stream line up with the uploaded geoset.
    // A model with no bones still has the viewer's root node, which skins it:
    // its geosets go rigid on node 0.
    gameSkins_.assign(geosets_.size(), nullptr);
    std::map<u32, std::shared_ptr<const d4p::D4TreeWind>> partWinds;
    constexpr std::array<u8, 8> kRigid{0, 0, 0, 0, 255, 0, 0, 0};
    for (usize gi = 0; gi < geosets_.size(); ++gi) {
        const Geoset& geoset = geosets_[gi];
        const d4::Chunk& chunk = PartAppearance(geoset.part).chunks[geoset.chunk];
        const d4::SubObject& so = chunk.lods[0].subObjects[geoset.subObject];
        const d4::VertexBuffer* vb = VertexBufferOf(chunk, so);
        const d4::IndexBuffer* ib = IndexBufferOf(chunk, so);
        const i32 bones = static_cast<i32>(PartAppearance(geoset.part).skeleton.bones.size());
        const auto nodeOf = [&](i32 bone) { return bone >= 0 && bone < bones ? NodeOf(geoset.part, bone) : 0; };
        // What any of its material's passes reads.
        bool meshUvs = false, tree = false;
        const auto reads = [&](const PassEntry& p) {
            meshUvs = meshUvs || (p.game && p.game->meshUvs);
            tree = tree || (p.game && p.game->tree);
        };
        if (const MaterialEntry* entry = MaterialOf(gi)) {
            reads(*entry);
            std::for_each(entry->later.begin(), entry->later.end(), reads);
        }
        auto skin = std::make_shared<d4p::D4GameSkin>();
        if (tree) {
            // One wind per part, as the game keeps one per appearance.
            std::shared_ptr<const d4p::D4TreeWind>& wind = partWinds[geoset.part];
            if (!wind)
                wind = std::make_shared<d4p::D4TreeWind>(PartAppearance(geoset.part).speedTreeWind);
            skin->wind = wind;
        }
        bool fits = true;
        u32 first = 0;
        for (const d4::Segment& seg : so.segments) {
            if (!vb || !ib || seg.vertexCount == 0)
                continue;
            const auto v = d4::decodeVertices(*vb, seg.firstVertex, seg.vertexCount);
            if (!v)
                continue;
            u32 count = 0;
            for (u32 k = 0; k + 2 < seg.indexCount; k += 3) {
                const usize at = static_cast<usize>(seg.indexOffset) + k;
                if (at + 2 >= ib->indices.size())
                    break;
                count += ib->indices[at] < seg.vertexCount && ib->indices[at + 1] < seg.vertexCount &&
                                 ib->indices[at + 2] < seg.vertexCount
                             ? 3
                             : 0;
            }
            d4p::D4GameSkin::Segment s{first, count, {}};
            first += count;
            const bool skinned = !seg.boneIds.empty() && v->blendIndices.size() == seg.vertexCount &&
                                 v->blendWeights.size() == seg.vertexCount;
            if (skinned) {
                // The game's lanes as they are: they index this palette.
                for (const i32 b : seg.boneIds)
                    s.nodes.push_back(nodeOf(b));
                for (u32 i = 0; i < seg.vertexCount; ++i) {
                    std::array<u8, 8>& lanes = skin->bones.emplace_back();
                    std::memcpy(&lanes[0], v->blendIndices[i].data(), 4);
                    std::memcpy(&lanes[4], v->blendWeights[i].data(), 4);
                }
            } else {
                // Rigid, as InfluenceOf reads it: entry 0, the bone parent.
                s.nodes.push_back(nodeOf(so.boneParent));
                skin->bones.insert(skin->bones.end(), seg.vertexCount, kRigid);
            }
            fits = fits && s.nodes.size() <= d4p::kD4PaletteBones;
            skin->segments.push_back(std::move(s));
            if (meshUvs) {
                // Absent or unreadable, they read zero, as the input assembler gives.
                const auto uv2 = d4::decodeSemantic(*vb, d4::VertexSemantic::Uv2, seg.firstVertex, seg.vertexCount);
                const auto uv3 = d4::decodeSemantic(*vb, d4::VertexSemantic::Uv3, seg.firstVertex, seg.vertexCount);
                for (u32 i = 0; i < seg.vertexCount; ++i)
                    skin->meshUvs.push_back({i < uv2.size() ? uv2[i].x : 0.0f, i < uv2.size() ? uv2[i].y : 0.0f,
                                             i < uv3.size() ? uv3[i].x : 0.0f, i < uv3.size() ? uv3[i].y : 0.0f});
            }
            if (tree) {
                const auto streams = d4p::D4DecodeTreeVertices(*vb, seg.firstVertex, seg.vertexCount);
                skin->tree.insert(skin->tree.end(), streams.begin(), streams.end());
            }
        }
        if (fits)
            gameSkins_[gi] = std::move(skin);
        else
            std::fprintf(stderr, "[d4] '%s': geoset %zu has a palette past %u bones; route B leaves it\n",
                         what.c_str(), gi, d4p::kD4PaletteBones);
    }
}

std::shared_ptr<const renderer::profiles::diablo4::D4GameSkin> D4ModelAdapter::GameSkin(usize g) const {
    return g < gameSkins_.size() ? gameSkins_[g] : nullptr;
}

const Matrix44f& D4ModelAdapter::RestWorld(usize n) const {
    static const Matrix44f kIdentity = Matrix44f::identity();
    return n < restWorld_.size() ? restWorld_[n] : kIdentity;
}

void D4ModelAdapter::InfluenceOf(u32 part, const d4::SubObject& so, const std::vector<i32>& palette,
                                 const std::array<u8, 4>* indices, const std::array<u8, 4>* weights,
                                 i32 (&nodes)[4], f32 (&w)[4]) const {
    const i32 bones = static_cast<i32>(PartAppearance(part).skeleton.bones.size());
    for (int lane = 0; lane < 4; ++lane) {
        nodes[lane] = 0;
        w[lane] = 0.0f;
    }
    if (indices && weights && !palette.empty()) {
        f32 total = 0.0f;
        for (int lane = 0; lane < 4; ++lane) {
            const u8 idx = (*indices)[lane];
            const u8 weight = (*weights)[lane];
            if (weight == 0 || idx >= palette.size() || palette[idx] < 0 || palette[idx] >= bones)
                continue;
            nodes[lane] = NodeOf(part, palette[idx]);
            w[lane] = weight / 255.0f;
            total += w[lane];
        }
        if (total > 0.0f)
            return;
    }
    // A static sub-object rides the root; a rigid one (an empty palette, or
    // no blend data) its bone parent.
    nodes[0] = so.boneParent >= 0 && so.boneParent < bones ? NodeOf(part, so.boneParent) : 0;
    w[0] = 1.0f;
}

// ---------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------

std::vector<MeshData> D4ModelAdapter::GetMeshes() {
    std::vector<MeshData> out;
    out.reserve(geosets_.size());
    const auto attrs = DescribeD4Vertex();
    for (usize gi = 0; gi < geosets_.size(); ++gi) {
        const Geoset& geoset = geosets_[gi];
        const d4::Chunk& chunk = PartAppearance(geoset.part).chunks[geoset.chunk];
        const d4::SubObject& so = chunk.lods[0].subObjects[geoset.subObject];

        MeshData md;
        md.geosetId = static_cast<i32>(gi);
        md.materialId = static_cast<i32>(gi);
        md.lod = 0;
        md.baked.stride = sizeof(D4Vertex);
        md.baked.attributes = attrs;
        std::vector<D4Vertex> vertices;
        const d4::VertexBuffer* vb = VertexBufferOf(chunk, so);
        const d4::IndexBuffer* ib = IndexBufferOf(chunk, so);
        for (const d4::Segment& seg : so.segments) {
            if (!vb || !ib || seg.vertexCount == 0)
                continue;
            const auto v = d4::decodeVertices(*vb, seg.firstVertex, seg.vertexCount);
            if (!v)
                continue;
            // The segment's indices count from its first vertex.
            const u32 base = static_cast<u32>(vertices.size());
            for (u32 k = 0; k + 2 < seg.indexCount; k += 3) {
                const usize at = static_cast<usize>(seg.indexOffset) + k;
                if (at + 2 >= ib->indices.size())
                    break;
                const u32 tri[3] = {ib->indices[at], ib->indices[at + 1], ib->indices[at + 2]};
                if (tri[0] >= seg.vertexCount || tri[1] >= seg.vertexCount || tri[2] >= seg.vertexCount)
                    continue;
                for (const u32 i : tri)
                    md.indices.push_back(base + i);
            }
            for (u32 i = 0; i < seg.vertexCount; ++i) {
                D4Vertex d;
                d.position = v->positions[i];
                d.normal = i < v->normals.size() ? Normalized(v->normals[i], {0, 0, 1}) : Vector3f{0, 0, 1};
                d.uv = i < v->uv0.size() ? v->uv0[i] : Vector2f{0, 0};
                d.uv1 = i < v->uv1.size() ? v->uv1[i] : d.uv;
                // White without a COLOR0 [inferred: what the game binds then is unread].
                d.color = i < v->colors.size() ? v->colors[i] : std::array<u8, 4>{255, 255, 255, 255};
                if (i < v->tangents.size()) {
                    const Vector4f& t = v->tangents[i];
                    const Vector3f r = Normalized({t.x, t.y, t.z}, {1, 0, 0});
                    d.tangent = {r.x, r.y, r.z, t.w < 0.0f ? -1.0f : 1.0f};
                } else {
                    d.tangent = {1, 0, 0, 1};
                }
                vertices.push_back(d);
                md.positions.push_back(d.position);
            }
        }
        md.baked.data.resize(vertices.size() * sizeof(D4Vertex));
        if (!vertices.empty())
            std::memcpy(md.baked.data.data(), vertices.data(), md.baked.data.size());
        out.push_back(std::move(md));
    }
    return out;
}

void D4ModelAdapter::GrowBy(::whiteout::flakes::ModelBounds& bounds, const Geoset& g) const {
    const d4::Chunk& chunk = PartAppearance(g.part).chunks[g.chunk];
    const d4::SubObject& so = chunk.lods[0].subObjects[g.subObject];
    if (const d4::VertexBuffer* vb = VertexBufferOf(chunk, so))
        for (const d4::Segment& seg : so.segments)
            for (const Vector4f& p :
                 d4::decodeSemantic(*vb, d4::VertexSemantic::Position, seg.firstVertex, seg.vertexCount))
                Grow(bounds, {p.x, p.y, p.z});
}

::whiteout::flakes::ModelBounds D4ModelAdapter::BoundsAt(i32 slot, std::span<const Matrix44f> pose) const {
    ::whiteout::flakes::ModelBounds bounds;
    for (const Geoset& g : geosets_) {
        if (g.slot != slot || g.material < 0)
            continue;
        if (pose.empty()) {
            GrowBy(bounds, g);
            continue;
        }
        const d4::Chunk& chunk = PartAppearance(g.part).chunks[g.chunk];
        const d4::SubObject& so = chunk.lods[0].subObjects[g.subObject];
        const d4::VertexBuffer* vb = VertexBufferOf(chunk, so);
        for (const d4::Segment& seg : so.segments) {
            const auto v = vb ? d4::decodeVertices(*vb, seg.firstVertex, seg.vertexCount) : std::nullopt;
            if (!v || v->positions.size() != seg.vertexCount)
                continue;
            const bool skinned = v->blendIndices.size() == seg.vertexCount && v->blendWeights.size() == seg.vertexCount;
            for (u32 i = 0; i < seg.vertexCount; ++i) {
                i32 nodes[4];
                f32 weights[4];
                InfluenceOf(g.part, so, seg.boneIds, skinned ? &v->blendIndices[i] : nullptr,
                            skinned ? &v->blendWeights[i] : nullptr, nodes, weights);
                Vector3f at{};
                for (int lane = 0; lane < 4; ++lane) {
                    const usize node = static_cast<usize>(nodes[lane]);
                    if (weights[lane] <= 0.0f || node >= pose.size())
                        continue;
                    const Vector3f rest{v->positions[i].x, v->positions[i].y, v->positions[i].z};
                    at += transform_point(transform_point(rest, inverseBind_[node]), pose[node]) * weights[lane];
                }
                Grow(bounds, at);
            }
        }
    }
    return bounds;
}

::whiteout::flakes::ModelBounds D4ModelAdapter::GetBounds() {
    // At rest the raw buffer draws, so the decoded positions are the box.
    ::whiteout::flakes::ModelBounds bounds;
    for (const bool shownOnly : {true, false}) {
        for (const Geoset& g : geosets_)
            if (!shownOnly || g.material >= 0)
                GrowBy(bounds, g);
        // Nothing shown still gives the view somewhere to look.
        if (bounds.valid)
            break;
    }
    return bounds;
}

// ---------------------------------------------------------------------------
// Textures
// ---------------------------------------------------------------------------

std::vector<TextureData> D4ModelAdapter::GetTextures() {
    std::vector<TextureData> out;
    const std::vector<std::string>& body = bodyTextures_.paths;
    out.reserve(textures_.size() + body.size());
    for (usize i = 0; i < textures_.size() + body.size(); ++i) {
        TextureData td;
        td.textureId = static_cast<i32>(i);
        td.replaceableId = 0;
        td.width = 0;
        td.height = 0;
        td.linearData = false;
        // A storage path: the texture pump reads the meta and its payload
        // tiers beside it (D4DecodeTexture).
        td.sharedKey = i < textures_.size() ? textures_[i].path : body[i - textures_.size()];
        out.push_back(std::move(td));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Skeleton and skinning
// ---------------------------------------------------------------------------

SkeletonData D4ModelAdapter::GetSkeleton() {
    SkeletonData sk;
    sk.nodeCount = static_cast<i32>(inverseBind_.size());
    sk.nodeParents = nodeParent_;
    sk.inverseBindMatrices = inverseBind_;
    sk.billboardFlags.assign(inverseBind_.size(), 0u);
    return sk;
}

std::vector<SkinWeightData> D4ModelAdapter::GetSkinWeights() {
    std::vector<SkinWeightData> out;
    if (appearance_->skeleton.bones.empty())
        return out;
    out.reserve(geosets_.size());
    for (usize gi = 0; gi < geosets_.size(); ++gi) {
        const Geoset& geoset = geosets_[gi];
        const d4::Chunk& chunk = PartAppearance(geoset.part).chunks[geoset.chunk];
        const d4::SubObject& so = chunk.lods[0].subObjects[geoset.subObject];
        const d4::VertexBuffer* vb = VertexBufferOf(chunk, so);
        SkinWeightData sw;
        sw.geosetId = static_cast<i32>(gi);
        sw.globalVertexIndices = true;
        for (const d4::Segment& seg : so.segments) {
            if (!vb || !IndexBufferOf(chunk, so) || seg.vertexCount == 0)
                continue;
            const auto v = d4::decodeVertices(*vb, seg.firstVertex, seg.vertexCount);
            if (!v)
                continue;
            const bool skinned = v->blendIndices.size() == seg.vertexCount && v->blendWeights.size() == seg.vertexCount;
            for (u32 i = 0; i < seg.vertexCount; ++i) {
                i32 nodes[4];
                f32 weights[4];
                InfluenceOf(geoset.part, so, seg.boneIds, skinned ? &v->blendIndices[i] : nullptr,
                            skinned ? &v->blendWeights[i] : nullptr, nodes, weights);
                auto& inf = sw.influences.emplace_back();
                for (int lane = 0; lane < 4; ++lane) {
                    inf.boneIdx[lane] = nodes[lane];
                    inf.weight[lane] = weights[lane];
                }
            }
        }
        out.push_back(std::move(sw));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Animation
// ---------------------------------------------------------------------------

std::vector<SequenceInfo> D4ModelAdapter::GetSequences() const {
    if (animation_)
        return animation_->SequenceTable();
    // Nothing to play still gives the actor a clock.
    SequenceInfo s;
    s.name = "Bind";
    s.startMs = 0;
    s.endMs = 1000;
    return {std::move(s)};
}

FrameState D4ModelAdapter::Evaluate(const PoseRequest& req) const {
    FrameState fs;
    if (!animation_ || !animation_->Pose(req, fs.boneWorldMatrices))
        fs.boneWorldMatrices = restWorld_;
    fs.geosetHidden.assign(geosets_.size(), 0);
    for (usize g = 0; g < geosets_.size(); ++g)
        fs.geosetHidden[g] = geosets_[g].material < 0 ? 1 : 0;
    return fs;
}

TransitionPolicy D4ModelAdapter::DefaultTransition() const {
    return animation_ ? animation_->Transitions() : TransitionPolicy{};
}

i32 D4ModelAdapter::RestSequence() const {
    return animation_ ? animation_->Rest() : -1;
}

void D4ModelAdapter::ResolvePhysics(const d4::Game& game, const d4::Actor* actor, const std::string& what) {
#if WDX_HAS_PHYSICS
    std::vector<std::string> issues;
    for (const Geoset& g : geosets_) {
        if (g.cloth < 0 || std::any_of(cloths_.begin(), cloths_.end(), [&](const auto& c) { return c.first == g.cloth; }))
            continue;
        auto cloth = game.cloth(g.cloth, &issues);
        cloths_.emplace_back(g.cloth, cloth ? std::make_shared<const d4::Cloth>(std::move(*cloth)) : nullptr);
    }
    if (actor && actor->physics) {
        const auto read = [&](i32 snoId) -> std::shared_ptr<const d4::Physics> {
            auto physics = snoId >= 0 ? game.physics(snoId, &issues) : std::nullopt;
            return physics ? std::make_shared<const d4::Physics>(std::move(*physics)) : nullptr;
        };
        const d4::ActorPhysicsData& data = *actor->physics;
        deathPhysics_ = read(data.physics);
        // The live rig runs on its own definition when the actor names one.
        livePhysics_ = data.partialRagdollPhysics >= 0 ? read(data.partialRagdollPhysics) : deathPhysics_;
        physicsMaterial_ = data.material;
        ragdollFollow_ = std::clamp(1.0f - data.partialRagdollResponsiveness, 0.0f, 1.0f);
    }
    for (const std::string& issue : issues)
        std::fprintf(stderr, "[d4] '%s': %s\n", what.c_str(), issue.c_str());
#else
    (void)game, (void)actor, (void)what;
#endif
}

const d4::Cloth* D4ModelAdapter::ClothDef(i32 snoId) const {
    for (const auto& [id, def] : cloths_)
        if (id == snoId)
            return def.get();
    return nullptr;
}

#if WDX_HAS_PHYSICS
renderer::profiles::diablo4::D4RigSource D4ModelAdapter::RigSource() const {
    renderer::profiles::diablo4::D4RigSource source;
    source.appearance = appearance_.get();
    source.live = livePhysics_;
    source.death = deathPhysics_;
    source.material = physicsMaterial_;
    source.follow = ragdollFollow_;
    // The merged skeleton's bone b is node b + 1, a dressed player's parts included.
    source.nodes.resize(appearance_ ? appearance_->skeleton.bones.size() : 0);
    for (usize b = 0; b < source.nodes.size(); ++b)
        source.nodes[b] = static_cast<i32>(b) + 1;
    return source;
}
#endif

bool D4ModelAdapter::HasDeathRagdoll() const {
#if WDX_HAS_PHYSICS
    // Asked every frame by the ribbon, so without the node table it does not read.
    renderer::profiles::diablo4::D4RigSource source;
    source.appearance = appearance_.get();
    source.death = deathPhysics_;
    return renderer::profiles::diablo4::D4HasDeathRagdoll(source);
#else
    return false;
#endif
}

const d4::ClothData* D4ModelAdapter::ClothDataOf(const Geoset& g) const {
    // The game's host reads chunk 0's LOD 0 sub-object (CLOTH_HOST §1.2).
    if (g.cloth < 0 || g.chunk != 0)
        return nullptr;
    const d4::Appearance& app = PartAppearance(g.part);
    if (app.chunks.empty() || app.chunks[0].lods.empty())
        return nullptr;
    const auto& subObjects = app.chunks[0].lods[0].subObjects;
    if (g.subObject >= subObjects.size() || subObjects[g.subObject].cloth.empty())
        return nullptr;
    const d4::Cloth* def = ClothDef(g.cloth);
    const d4::ClothData& data = subObjects[g.subObject].cloth[0];
    // `ClothHost_Create` refuses a tuning density below 1e-6.
    return def && def->density >= 1.0e-6f && data.vertexCount != 0 ? &data : nullptr;
}

bool D4ModelAdapter::HasLivePhysics() const {
#if WDX_HAS_PHYSICS
    if (!appearance_ || particlesAlone_)
        return false;
    renderer::profiles::diablo4::D4RigSource rig;
    rig.appearance = appearance_.get();
    rig.live = livePhysics_;
    return renderer::profiles::diablo4::D4HasLiveRig(rig) ||
           std::any_of(geosets_.begin(), geosets_.end(), [&](const Geoset& g) { return ClothDataOf(g) != nullptr; });
#else
    return false;
#endif
}

void D4ModelAdapter::CreatePoseStages(renderer::animation::PoseStageList& out) const {
#if WDX_HAS_PHYSICS
    namespace d4p = renderer::profiles::diablo4;
    if (!appearance_ || particlesAlone_)
        return;
    // A switch of the actor's own: this adapter may be every actor's of its look.
    if (auto stage = d4p::CreateD4PhysicsStage(RigSource(), std::make_shared<d4p::D4PhysicsControl>()))
        out.push_back(std::move(stage));

    // Cloth after the rig, so a cape reads the bones the ragdoll moved: one piece per
    // sub-object that has any.
    std::vector<renderer::physics::ClothPiece> pieces;
    for (const Geoset& g : geosets_) {
        const d4::ClothData* data = ClothDataOf(g);
        if (!data)
            continue;
        const d4::Appearance& app = PartAppearance(g.part);
        std::vector<i32> nodes(app.skeleton.bones.size());
        for (usize b = 0; b < nodes.size(); ++b)
            nodes[b] = NodeOf(g.part, static_cast<i32>(b));
        pieces.push_back(d4p::D4BuildClothPiece(app, *data, *ClothDef(g.cloth), appearance_->skeleton.clothCapsules,
                                                std::move(nodes)));
    }
    if (auto stage = renderer::physics::CreateCookedClothStage(std::move(pieces)))
        out.push_back(std::move(stage));
#else
    (void)out;
#endif
}

} // namespace whiteout::flakes::io
