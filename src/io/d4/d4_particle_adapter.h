#pragma once

// A Diablo IV `ParticleSystem` view as the renderer's `d4::EmitterDesc`: its
// paths routed by field name to the channels the runtime evaluates, and its
// material's texture animations.

#include "renderer/particle/d4/d4_emitter_desc.h"
#include "renderer/particle/d4/d4_path.h"

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::sno {
class SnoReader;
}

namespace whiteout::sno::d4 {
struct Actor;
struct InterpPath;
struct Light;
struct Material;
struct ParticleSystem;
struct Physics;
struct Rope;
struct Trail;
struct VectorField;
} // namespace whiteout::sno::d4

namespace whiteout::flakes::renderer::particle::d4 {
struct RopeDesc;
struct TrailDesc;
} // namespace whiteout::flakes::renderer::particle::d4

namespace whiteout::flakes::renderer::effects {
struct D4LightDesc;
}

namespace whiteout::flakes::io {

/// A stored path as the runtime evaluates it.
renderer::particle::d4::Path ToD4Path(const sno::d4::InterpPath& in);

/// The desc, its capability mask computed, with @p physics its `.phy` when it
/// has one; the material is left for the caller, which knows the textures.
std::shared_ptr<renderer::particle::d4::EmitterDesc> BuildD4EmitterDesc(const sno::d4::ParticleSystem& ps,
                                                                        const sno::d4::Physics* physics = nullptr);

/// A `LightDefinition`'s instance data and its tStateA paths, as the light
/// runtime reads them.
std::shared_ptr<renderer::effects::D4LightDesc> BuildD4LightDesc(const sno::d4::Light& light);

/// A `TrailDefinition`, its paths by field name; the material is the caller's.
std::shared_ptr<renderer::particle::d4::TrailDesc> BuildD4TrailDesc(const sno::d4::Trail& trail);

/// A `RopeDefinition`, its paths by field name, and its `.phy` when it has
/// one (a Verlet chain); the material is the caller's.
std::shared_ptr<renderer::particle::d4::RopeDesc> BuildD4RopeDesc(const sno::d4::Rope& rope,
                                                                  const sno::d4::Physics* physics);

/// A system's `snoVectorField` grid, for the desc's `vectorField`.
std::shared_ptr<const renderer::particle::d4::VectorFieldGrid> BuildD4VectorField(const sno::d4::VectorField& field);

/// A mesh system's actor (`snoActor`): its scale range and limit, and its
/// bounds, into @p desc.
void AddD4MeshActor(renderer::particle::d4::EmitterDesc& desc, const sno::d4::Actor& actor);

/// A texture's size and `ptFrame` rectangles, off its meta `.tex`.
struct D4TextureFrames {
    u32 width = 0, height = 0;
    std::vector<renderer::particle::d4::TexFrame> frames;
};
std::optional<D4TextureFrames> ReadD4TextureFrames(const sno::SnoReader& reader, std::span<const u8> meta);

/// @p material's textures and their first animation layers into @p desc,
/// with its flipbook life (`ParticleSystem`'s texture-animation context).
/// @p frames reads a texture by SNO id; it is asked only for the flipbooks'
/// and the primary texture's (slot 1).
void AddD4TexAnims(renderer::particle::d4::EmitterDesc& desc, const sno::d4::Material& material,
                   const std::function<std::optional<D4TextureFrames>(i32)>& frames);

/// What moves of @p material (every texture's first layer, the animated
/// values); null when nothing does. @p frames as above, for the flipbooks.
std::shared_ptr<const renderer::particle::d4::MaterialAnimDesc>
BuildD4MaterialAnim(const sno::d4::Material& material,
                    const std::function<std::optional<D4TextureFrames>(i32)>& frames);
/// Its animated values alone: a particle system's.
std::shared_ptr<const renderer::particle::d4::MaterialAnimDesc> BuildD4MaterialValues(const sno::d4::Material& material);

} // namespace whiteout::flakes::io
