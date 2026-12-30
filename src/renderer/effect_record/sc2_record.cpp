#include "renderer/effect_record/sc2_record.h"

#include "io/m3/m3_model_adapter.h"
#include "renderer/particle/base/particle2_emitter.h"
#include "renderer/particle/particle_adapters.h"
#include "renderer/particle/sc2/sc2_compose.h"
#include "renderer/particle/sc2/sc2_kernel_types.h"
#include "renderer/profiles/sc2_heroes/m3_surface_table.h"
#include "renderer/ribbon/ribbon_desc.h"
#include "renderer/ribbon/ribbon_emitter.h"
#include "renderer/ribbon/ribbon_frame_state.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/pose_request.h"
#include "whiteout/flakes/util/coordinate_system.h"

#include <bit>
#include <cmath>
#include <limits>
#include <memory>
#include <unordered_set>

namespace whiteout::flakes::effect_record {

namespace {

namespace rp = ::whiteout::flakes::renderer::particle;
namespace rb = ::whiteout::flakes::renderer::ribbon;

/// A path pose as the host's world matrix: row vectors, translation in row 3.
Matrix44f HostMatrix(const std::array<std::array<f32, 4>, 3>& m) {
    Matrix44f out = Matrix44f::identity();
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            out.data[c][r] = m[r][c];
    for (int r = 0; r < 3; ++r)
        out.data[3][r] = m[r][3];
    return out;
}

Vector3f Apply(const Vector3f& p, const Matrix44f& m) {
    return {p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
            p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
            p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

/// A particle the crossing baked into a quad on bones (D§12.4): its geoset,
/// the bone it is skinned to and that bone's parent (its facing), its four
/// corners at the bind by the corner of the texture they draw, and the
/// layers its colour and coverage multiplies ride.
struct BakedQuad {
    std::size_t geoset = 0;
    u32 bone = 0;
    u32 facing = 0;
    std::array<Vector3f, 4> corners{};
    std::array<f32, 4> tint{1.0f, 1.0f, 1.0f, 1.0f};
    const ::whiteout::m3::TextureLayer* colour = nullptr;
    const ::whiteout::m3::TextureLayer* coverage = nullptr;
    i32 colourId = -1, coverageId = -1;
    bool team = false;
    f32 emissive = 1.0f;
};

/// The quads of @p adapter's `Bake_` materials, by geoset.
std::vector<BakedQuad> BakedQuads(const io::M3ModelAdapter& adapter) {
    std::vector<BakedQuad> out;
    const ::whiteout::m3::Model& model = adapter.SourceModel();
    const auto regions = adapter.EmittedRegions();
    const auto materials = adapter.EmittedMaterials();
    if (model.divisions.empty() || adapter.DivisionIndex() >= model.divisions.size())
        return out;
    const auto& division = model.divisions[adapter.DivisionIndex()];
    const std::vector<Vector3f> positions = model.vertices.getPositions();
    const std::vector<::whiteout::m3::ColorBGRA> colors = model.vertices.getColors();
    for (std::size_t g = 0; g < regions.size() && g < materials.size(); ++g) {
        if (materials[g] >= model.materialMaps.size() || regions[g] >= division.regions.size())
            continue;
        const auto& map = model.materialMaps[materials[g]];
        if (map.materialType != ::whiteout::m3::MaterialType::Standard ||
            map.materialIndex >= model.standardMaterials.size())
            continue;
        const auto& mat = model.standardMaterials[map.materialIndex];
        const auto& region = division.regions[regions[g]];
        if (mat.name.rfind("Bake_", 0) != 0 || region.vertexCount < 4 ||
            region.firstVertex + region.vertexCount > positions.size() ||
            region.boneLookupCount == 0 || region.firstBoneLookup >= model.boneLookup.size())
            continue;
        BakedQuad q;
        q.geoset = g;
        q.bone = model.boneLookup[region.firstBoneLookup];
        if (q.bone >= model.bones.size() || q.bone >= model.initialReference.size())
            continue;
        q.facing = model.bones[q.bone].parentIndex;
        // The corners by where they sit on the quad's bone at the bind: the
        // crossing lays them at ±1 on its x (width) and z (height), less
        // width less height first, then round.
        for (u32 k = 0; k < region.vertexCount; ++k) {
            const Vector3f& p = positions[region.firstVertex + k];
            const Vector3f local = Apply(p, model.initialReference[q.bone].matrix);
            const bool right = local.x > 0.0f, top = local.z > 0.0f;
            q.corners[top ? (right ? 2 : 3) : (right ? 1 : 0)] = p;
        }
        if (region.firstVertex < colors.size()) {
            const auto& c = colors[region.firstVertex];
            q.tint = {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
        }
        constexpr u8 kTeamEmissiveAdd = 4;
        q.team = mat.emissiveLayer1.has_value() &&
                 static_cast<u8>(mat.emissiveBlendMode1) == kTeamEmissiveAdd;
        q.emissive = mat.hdrEmissiveMultiplier;
        const io::M3LayerSlot colourSlot =
            q.team ? io::M3LayerSlot::Emissive : io::M3LayerSlot::Diffuse;
        q.colour = q.team ? (mat.emissiveLayer1 ? &*mat.emissiveLayer1 : nullptr)
                          : (mat.diffuseLayer ? &*mat.diffuseLayer : nullptr);
        q.coverage = mat.alphaLayer1 ? &*mat.alphaLayer1 : nullptr;
        q.colourId = io::M3UvTransformId(map.materialIndex, colourSlot);
        q.coverageId = io::M3UvTransformId(map.materialIndex, io::M3LayerSlot::AlphaMask);
        out.push_back(q);
    }
    return out;
}

} // namespace

std::optional<Recording> RecordSc2(std::span<const u8> m3, const Sc2RecordOptions& options,
                                   std::string& error) {
    const std::shared_ptr<io::M3ModelAdapter> adapter =
        io::M3ModelAdapter::Load(ContentRef::FromPath("recorded.m3"), m3);
    if (!adapter) {
        error = "the .m3 does not load";
        return std::nullopt;
    }
    const auto configs = adapter->GetSc2ParticleConfigs();
    const std::vector<BakedQuad> baked = BakedQuads(*adapter);
    const auto ribbonConfigs = adapter->GetSc2RibbonConfigs();
    if (configs.empty() && baked.empty() && ribbonConfigs.empty()) {
        error = "the .m3 holds no particle system";
        return std::nullopt;
    }
    const auto sequences = adapter->GetSequences();
    // A sequence's length, and whether it loops.
    const auto timing = [&](i32 sequence) {
        std::pair<i32, bool> out{0, true};
        if (sequence >= 0 && static_cast<std::size_t>(sequence) < sequences.size()) {
            const auto& s = sequences[static_cast<std::size_t>(sequence)];
            out = {std::max(0, s.endMs - s.startMs), !s.nonLooping};
        }
        return out;
    };
    const i32 thenMs = std::isfinite(options.thenAt)
                           ? static_cast<i32>(std::lround(options.thenAt * 1000.0f))
                           : std::numeric_limits<i32>::max();

    Recording rec;
    rec.seed = options.seed;
    rec.dt = options.dt;
    // The materials, as the viewer reads them at load (`model_loader.cpp`):
    // a particle's flipbook plays only where its material maps one.
    const auto table = renderer::profiles::sc2_heroes::BuildM3SurfaceTable(
        adapter->SourceModel(), adapter->EmittedRegions(), adapter->EmittedMaterials());
    std::vector<std::unique_ptr<rp::Emitter2>> emitters;
    // Each emitter's diffuse gain: the colour as it shows is the vertex colour
    // times it. The game adds the diffuse as rgb * alpha and its multiply scales
    // both, so the gain is the multiply's square. A team glow with no diffuse shows the
    // team's colour times the emissive multiplier and the core lighting's
    // HDREmisMultiplier (0.56, `sc2_light_rig.cpp`) instead, which the vertex
    // colour tints after (psmaterial.fx).
    std::vector<std::array<f32, 3>> gains(configs.size(), {1.0f, 1.0f, 1.0f});
    // The layers the colour's and the coverage's multiplies ride, and their
    // rests: a track that drives one (a fade on stop, D§14.4) scales them.
    std::vector<std::array<i32, 2>> multiplies(configs.size(), {-1, -1});
    std::vector<std::array<f32, 2>> rests(configs.size(), {1.0f, 1.0f});
    std::vector<bool> squared(configs.size(), false);
    for (std::size_t i = 0; i < configs.size(); ++i) {
        auto em = std::make_unique<rp::Emitter2>();
        auto desc = rp::DescFromSc2ParticleConfig(configs[i], configs);
        if (const auto range = table->ParticleSurfaces(i); range.count > 0)
            if (const auto* surf = table->Surface(static_cast<u32>(range.first))) {
                desc->sc2.look.flipbookUv =
                    renderer::profiles::sc2_heroes::M3ParticleFlipbookUv(*surf);
                const auto& diffuse =
                    surf->layers[static_cast<u32>(io::M3LayerSlot::Diffuse)];
                const auto& emissive =
                    surf->layers[static_cast<u32>(io::M3LayerSlot::Emissive)];
                const auto& mask = surf->layers[static_cast<u32>(io::M3LayerSlot::AlphaMask)];
                constexpr u8 kTeamEmissiveAdd = 4;
                if (diffuse.mode != 0) {
                    gains[i].fill(diffuse.tint.x * diffuse.tint.x);
                    squared[i] = true;
                    multiplies[i][0] = diffuse.uvTransformId;
                    rests[i][0] = diffuse.tint.x;
                } else if (emissive.mode != 0 && emissive.blendOp == kTeamEmissiveAdd) {
                    for (std::size_t c = 0; c < 3; ++c)
                        gains[i][c] = options.team[c] * surf->emissiveMultiplier * 0.56f;
                    multiplies[i][0] = emissive.uvTransformId;
                    rests[i][0] = emissive.tint.x;
                }
                if (mask.mode != 0) {
                    multiplies[i][1] = mask.uvTransformId;
                    rests[i][1] = mask.tint.x;
                }
            }
        em->SetDesc(std::move(desc));
        em->SetSeed(options.seed * 7919u + static_cast<u32>(i));
        if (options.ground)
            em->SetGroundQuery([z = *options.ground](const Vector3f& pos, f32 up, f32 down, f32& out) {
                if (z > pos.z + up || z < pos.z - down)
                    return false;
                out = z;
                return true;
            });
        emitters.push_back(std::move(em));
        LayerInfo info;
        info.name = "PAR_" + std::to_string(i);
        info.drawn = true;
        info.renderers = 1;
        rec.layers.push_back(std::move(info));
    }
    // Each baked quad after them: a layer of one particle that never dies.
    for (const BakedQuad& q : baked) {
        LayerInfo info;
        info.name = "BAKE_" + std::to_string(q.geoset);
        info.drawn = true;
        info.renderers = 1;
        rec.layers.push_back(std::move(info));
    }
    // Each ribbon after them: a layer whose particles are its strip's nodes
    // as the build lays them, their size the half width, their life ratio
    // the node's age, their colour times the diffuse's multiply.
    std::vector<rb::RibbonEmitter> ribbons;
    std::vector<f32> ribbonGains;
    std::vector<std::array<i32, 2>> ribbonMultiplies;
    std::vector<std::array<f32, 2>> ribbonRests;
    for (std::size_t i = 0; i < ribbonConfigs.size(); ++i) {
        ribbons.emplace_back(rb::DescFromSc2Config(ribbonConfigs[i]));
        f32 gain = 1.0f;
        std::array<i32, 2> multiply{-1, -1};
        std::array<f32, 2> rest{1.0f, 1.0f};
        if (const auto range = table->RibbonSurfaces(i); range.count > 0)
            if (const auto* surf = table->Surface(static_cast<u32>(range.first))) {
                const auto& diffuse = surf->layers[static_cast<u32>(io::M3LayerSlot::Diffuse)];
                const auto& mask = surf->layers[static_cast<u32>(io::M3LayerSlot::AlphaMask)];
                if (diffuse.mode != 0) {
                    gain = diffuse.tint.x * diffuse.tint.x;
                    multiply[0] = diffuse.uvTransformId;
                    rest[0] = diffuse.tint.x;
                }
                if (mask.mode != 0) {
                    multiply[1] = mask.uvTransformId;
                    rest[1] = mask.tint.x;
                }
            }
        ribbonGains.push_back(gain);
        ribbonMultiplies.push_back(multiply);
        ribbonRests.push_back(rest);
        LayerInfo info;
        info.name = "RIB_" + std::to_string(i);
        info.drawn = true;
        info.renderers = 1;
        rec.layers.push_back(std::move(info));
    }
    std::vector<rp::sc2::SquirtMemory> clocks(configs.size());
    std::vector<std::unordered_set<u64>> previous(configs.size());
    const Matrix44f view = Matrix44f::identity();
    i32 lastMs = 0;
    for (u32 f = 0; f < options.frames; ++f) {
        Frame frame;
        frame.time = static_cast<f32>(f + 1) * options.dt;
        frame.emitter = options.path.At(frame.time);
        const i32 ms = static_cast<i32>(std::lround(frame.time * 1000.0f));
        // The model's global loops play from its start, as the viewer layers
        // them (`ClipPlaylist::ReconcileGlobals`): a concurrent one above the
        // clip, any other below it.
        std::vector<ClipRef> clips;
        const auto globalLoop = [&](std::size_t s) {
            ClipRef g;
            g.sequence = static_cast<i32>(s);
            const i32 len = std::max(1, sequences[s].endMs - sequences[s].startMs);
            g.timeMs = ms % len;
            g.elapsedMs = ms;
            g.loop = true;
            g.mask = sequences[s].concurrent ? ClipMask::Abstain : ClipMask::FillDefault;
            g.global = true;
            return g;
        };
        // The last of the file's loops is the newest, which wins a tie.
        for (std::size_t s = sequences.size(); s-- > 0;)
            if (sequences[s].alwaysPlays && sequences[s].concurrent)
                clips.push_back(globalLoop(s));
        // The clip, or the one it changes to, from that one's start.
        const bool changed = options.then >= 0 && ms > thenMs;
        const i32 at = changed ? ms - thenMs : ms;
        ClipRef clip;
        clip.sequence = changed ? options.then : options.sequence;
        const auto [length, loops] = timing(clip.sequence);
        clip.elapsedMs = at;
        clip.timeMs = length > 0 ? (loops ? at % length : std::min(at, length)) : 0;
        clip.loop = loops;
        clips.push_back(clip);
        for (std::size_t s = 0; s < sequences.size(); ++s)
            if (sequences[s].alwaysPlays && !sequences[s].concurrent)
                clips.push_back(globalLoop(s));
        PoseRequest pose;
        pose.clips = clips;
        pose.globalTimeMs = ms;
        // Placed as the viewer places a StarCraft II actor: its basis turned
        // to the default one first (`ModelInstance::ScaledWorldTransform`),
        // so the recording reads in the cornflakes recorder's axes.
        pose.world = renderer::CoordinateSystem::BasisChange(renderer::CoordSpace::Sc2,
                                                             renderer::kDefaultCoordSpace) *
                     HostMatrix(frame.emitter);
        const renderer::model::FrameState state = adapter->Evaluate(pose);
        // As the actor layer drives each one (actor_eval.cpp).
        for (const auto& ps : state.particleStates) {
            if (ps.modelParticle || ps.emitterId < 0 ||
                static_cast<std::size_t>(ps.emitterId) >= emitters.size())
                continue;
            const std::size_t k = static_cast<std::size_t>(ps.emitterId);
            rp::Emitter2& em = *emitters[k];
            em.ApplyState(ps);
            em.SetSceneSc2(view, 1.0f);
            const rp::sc2::Crossing crossing = rp::sc2::CrossSquirtKeys(
                em.Desc().sc2, state.sc2AnimPlayers, clocks[k], ms - lastMs);
            for (std::size_t s = 0; s < crossing.bursts.size(); ++s)
                if (crossing.bursts[s] != 0)
                    em.QueueBurst(static_cast<u32>(s), crossing.bursts[s]);
            em.SetActiveSequenceSc2(rp::sc2::ActiveSequence(state.sc2AnimPlayers));
            em.SetPlayerSpeedSc2(state.sc2AnimPlayers.empty() ? 0.0f : 1.0f);
        }
        lastMs = ms;
        // A layer's multiply where a track drives it this frame, over its rest.
        const auto drivenScale = [&](i32 id, f32 rest) {
            if (id >= 0 && rest > 0.0f)
                for (const auto& lc : state.layerColors)
                    if (lc.layerId == id)
                        return lc.multiply / rest;
            return 1.0f;
        };
        frame.layers.resize(emitters.size());
        std::vector<rp::sc2::RoutedSpawnRequest> routed;
        for (std::size_t k = 0; k < emitters.size(); ++k) {
            emitters[k]->Update(options.dt, 1.0f);
            // What it asks of its children (trail and collision spawns) goes
            // to theirs right after its step, as the particle service hands
            // it over: one later in the walk takes it this frame.
            routed.clear();
            emitters[k]->DrainSpawnRequests(routed);
            for (const rp::sc2::RoutedSpawnRequest& r : routed) {
                const std::size_t to = static_cast<std::size_t>(r.targetEmitterId);
                if (r.targetEmitterId >= 0 && to < emitters.size())
                    emitters[to]->QueueSpawnRequest(r.req);
            }
            const f32 colourShare = drivenScale(multiplies[k][0], rests[k][0]);
            const f32 colourScale = squared[k] ? colourShare * colourShare : colourShare;
            const f32 coverageScale = drivenScale(multiplies[k][1], rests[k][1]);
            // A tail's quad as drawn (six corners each, `BuildQuads`): its
            // centre, which a Trail draws behind the particle, and its length
            // along the velocity, as the cornflakes recorder's Axis0. A
            // Pinned quad runs from where its particle was born, the first
            // point of its path, to where it is: read off those, as its
            // corners have no width seen end on, which this camera sees
            // every upright one.
            const rp::sc2::InstanceType type =
                rp::sc2::InstanceTypeOf(emitters[k]->Desc().sc2.look.instanceType);
            std::vector<rp::sc2::InspectedParticle> live;
            std::vector<renderer::Vertex> quads;
            std::vector<Vector3f> paths;
            emitters[k]->InspectBuildSc2(view, live, &quads,
                                         type == rp::sc2::InstanceType::Pinned ? &paths : nullptr);
            const bool pinned = type == rp::sc2::InstanceType::Pinned &&
                                paths.size() == rp::sc2::kInspectPathSamples * live.size();
            const bool tails =
                (type == rp::sc2::InstanceType::Tail || type == rp::sc2::InstanceType::Trail) &&
                quads.size() == 6 * live.size();
            LayerFrame& lf = frame.layers[k];
            std::unordered_set<u64> ids;
            for (std::size_t i = 0; i < live.size(); ++i) {
                const rp::sc2::InspectedParticle& p = live[i];
                Particle q;
                q.id = (static_cast<u64>(p.slot) << 32) | std::bit_cast<u32>(p.birthTime);
                q.life = p.lifetime;
                q.lifeRatio = p.lifetime > 0.0f ? p.age / p.lifetime : 0.0f;
                const auto set = [&](Stream s, Lanes v) {
                    q.v[static_cast<std::size_t>(s)] = v;
                    q.has |= 1u << static_cast<u32>(s);
                };
                set(Stream::Position, {p.position.x, p.position.y, p.position.z, 0.0f});
                if (tails) {
                    // Corners 0 and 2 are (−1, +1) and (−1, −1) of `kCorners`.
                    const renderer::Vertex* c = &quads[6 * i];
                    Lanes centre{}, axis{};
                    for (int a = 0; a < 3; ++a) {
                        centre[a] = 0.25f * (c[0].position.data[a] + c[1].position.data[a] +
                                             c[2].position.data[a] + c[3].position.data[a]);
                        axis[a] = c[0].position.data[a] - c[2].position.data[a];
                    }
                    set(Stream::Position, centre);
                    set(Stream::Axis0, axis);
                }
                if (pinned) {
                    const Vector3f& born = paths[rp::sc2::kInspectPathSamples * i];
                    set(Stream::Position, {0.5f * (born.x + p.position.x),
                                           0.5f * (born.y + p.position.y),
                                           0.5f * (born.z + p.position.z), 0.0f});
                    set(Stream::Axis0, {p.position.x - born.x, p.position.y - born.y,
                                        p.position.z - born.z, 0.0f});
                }
                set(Stream::Size, {p.size, 0.0f, 0.0f, 0.0f});
                set(Stream::Color,
                    {p.color[0] * gains[k][0] * colourScale, p.color[1] * gains[k][1] * colourScale,
                     p.color[2] * gains[k][2] * colourScale, p.color[3] * coverageScale});
                // Radians, as the cornflakes recorder's stream is.
                set(Stream::Rotation, {p.angle, 0.0f, 0.0f, 0.0f});
                if (p.cell >= 0)
                    set(Stream::TextureID, {static_cast<f32>(p.cell), 0.0f, 0.0f, 0.0f});
                ids.insert(q.id);
                if (!previous[k].count(q.id))
                    ++lf.births;
                lf.particles.push_back(q);
            }
            for (const u64 id : previous[k])
                if (!ids.count(id))
                    lf.deaths.push_back(id);
            previous[k] = std::move(ids);
        }
        // A baked quad as drawn: its corners through its bone's skin matrix
        // (IREF, the bone's pose, the actor), its half width and height, its
        // spin from its facing's width toward its height, and its colour as
        // the vertex colour times the driven multiplies.
        const auto multiplyOf = [&](const ::whiteout::m3::TextureLayer* layer, i32 id) {
            if (layer == nullptr)
                return 1.0f;
            for (const auto& lc : state.layerColors)
                if (lc.layerId == id)
                    return lc.multiply;
            return io::M3LayerMultiply(*layer, layer->rgbMultiply.initValue);
        };
        const ::whiteout::m3::Model& source = adapter->SourceModel();
        for (std::size_t b = 0; b < baked.size(); ++b) {
            const BakedQuad& q = baked[b];
            LayerFrame& lf = frame.layers.emplace_back();
            if ((q.geoset < state.geosetHidden.size() && state.geosetHidden[q.geoset]) ||
                q.bone >= state.boneWorldMatrices.size() ||
                q.bone >= source.initialReference.size())
                continue;
            const Matrix44f skin = source.initialReference[q.bone].matrix *
                                   state.boneWorldMatrices[q.bone] * pose.world;
            std::array<Vector3f, 4> c;
            for (std::size_t k = 0; k < 4; ++k)
                c[k] = Apply(q.corners[k], skin);
            Particle p;
            p.id = 1;
            p.life = std::numeric_limits<f32>::infinity();
            p.lifeRatio = 0.0f;
            const auto set = [&](Stream s, Lanes v) {
                p.v[static_cast<std::size_t>(s)] = v;
                p.has |= 1u << static_cast<u32>(s);
            };
            const Vector3f centre = (c[0] + c[1] + c[2] + c[3]) * 0.25f;
            const Vector3f width = (c[1] - c[0]) * 0.5f, height = (c[3] - c[0]) * 0.5f;
            set(Stream::Position, {centre.x, centre.y, centre.z, 0.0f});
            set(Stream::Size, {width.length(), 0.0f, 0.0f, 0.0f});
            set(Stream::Size2, {width.length(), height.length(), 0.0f, 0.0f});
            f32 spin = 0.0f;
            if (q.facing < state.boneWorldMatrices.size()) {
                const Matrix44f face = state.boneWorldMatrices[q.facing] * pose.world;
                const Vector3f right{face.data[0][0], face.data[0][1], face.data[0][2]};
                const Vector3f up{face.data[2][0], face.data[2][1], face.data[2][2]};
                spin = std::atan2(width.dot(up), width.dot(right));
            }
            set(Stream::Rotation, {spin, 0.0f, 0.0f, 0.0f});
            std::array<f32, 3> gain{1.0f, 1.0f, 1.0f};
            const f32 m = multiplyOf(q.colour, q.colourId);
            for (std::size_t l = 0; l < 3; ++l)
                gain[l] = q.team ? options.team[l] * q.emissive * 0.56f * m : m * m;
            set(Stream::Color, {q.tint[0] * gain[0], q.tint[1] * gain[1], q.tint[2] * gain[2],
                                q.tint[3] * multiplyOf(q.coverage, q.coverageId)});
            if (previous.size() <= emitters.size() + b)
                previous.resize(emitters.size() + b + 1);
            if (previous[emitters.size() + b].empty())
                ++lf.births;
            previous[emitters.size() + b] = {p.id};
            lf.particles.push_back(p);
        }
        for (const auto& rs : state.ribbonStates)
            if (rs.emitterId >= 0 && static_cast<std::size_t>(rs.emitterId) < ribbons.size())
                ribbons[static_cast<std::size_t>(rs.emitterId)].SetState(
                    rb::ToRibbonState(rs, rb::GroundQuery{}));
        const std::size_t ribbonBase = emitters.size() + baked.size();
        if (previous.size() < ribbonBase + ribbons.size())
            previous.resize(ribbonBase + ribbons.size());
        for (std::size_t k = 0; k < ribbons.size(); ++k) {
            ribbons[k].Update(options.dt);
            std::vector<rb::Sc2Node> nodes;
            ribbons[k].Sc2Nodes(nodes);
            const f32 colourShare = drivenScale(ribbonMultiplies[k][0], ribbonRests[k][0]);
            const f32 colourScale = colourShare * colourShare;
            const f32 coverageScale = drivenScale(ribbonMultiplies[k][1], ribbonRests[k][1]);
            LayerFrame& lf = frame.layers.emplace_back();
            std::unordered_set<u64> ids;
            // The lifetime its track samples this frame (the WC3 field is not
            // the SC2 one).
            const f32 life = ribbons[k].State().sc2.lifetime;
            for (const rb::Sc2Node& n : nodes) {
                Particle q;
                // By its birth: an element's index moves as older ones retire.
                q.id = std::bit_cast<u32>(n.birthU);
                q.life = life;
                q.lifeRatio = n.fAge;
                const auto set = [&](Stream s, Lanes v) {
                    q.v[static_cast<std::size_t>(s)] = v;
                    q.has |= 1u << static_cast<u32>(s);
                };
                set(Stream::Position, {n.pos.x, n.pos.y, n.pos.z, 0.0f});
                set(Stream::Size, {n.size, 0.0f, 0.0f, 0.0f});
                const f32 g = ribbonGains[k] * colourScale;
                set(Stream::Color,
                    {n.color.x * g, n.color.y * g, n.color.z * g, n.color.w * coverageScale});
                set(Stream::TextureU, {n.v, 0.0f, 0.0f, 0.0f});
                ids.insert(q.id);
                if (!previous[ribbonBase + k].count(q.id))
                    ++lf.births;
                lf.particles.push_back(q);
            }
            for (const u64 id : previous[ribbonBase + k])
                if (!ids.count(id))
                    lf.deaths.push_back(id);
            previous[ribbonBase + k] = std::move(ids);
        }
        rec.frames.push_back(std::move(frame));
    }
    return rec;
}

} // namespace whiteout::flakes::effect_record
