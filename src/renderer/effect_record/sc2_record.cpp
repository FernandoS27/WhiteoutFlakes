#include "renderer/effect_record/sc2_record.h"

#include "io/m3/m3_model_adapter.h"
#include "renderer/particle/base/particle2_emitter.h"
#include "renderer/particle/particle_adapters.h"
#include "renderer/particle/sc2/sc2_compose.h"
#include "renderer/particle/sc2/sc2_kernel_types.h"
#include "renderer/profiles/sc2_heroes/m3_surface_table.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/pose_request.h"
#include "whiteout/flakes/util/coordinate_system.h"

#include <bit>
#include <cmath>
#include <memory>
#include <unordered_set>

namespace whiteout::flakes::effect_record {

namespace {

namespace rp = ::whiteout::flakes::renderer::particle;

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
    if (configs.empty()) {
        error = "the .m3 holds no particle system";
        return std::nullopt;
    }
    const auto sequences = adapter->GetSequences();
    i32 length = 0;
    bool loops = true;
    if (options.sequence >= 0 && static_cast<std::size_t>(options.sequence) < sequences.size()) {
        const auto& s = sequences[static_cast<std::size_t>(options.sequence)];
        length = std::max(0, s.endMs - s.startMs);
        loops = !s.nonLooping;
    }

    Recording rec;
    rec.seed = options.seed;
    rec.dt = options.dt;
    // The materials, as the viewer reads them at load (`model_loader.cpp`):
    // a particle's flipbook plays only where its material maps one.
    const auto table = renderer::profiles::sc2_heroes::BuildM3SurfaceTable(
        adapter->SourceModel(), adapter->EmittedRegions(), adapter->EmittedMaterials());
    std::vector<std::unique_ptr<rp::Emitter2>> emitters;
    // Each emitter's diffuse multiply: the colour as it shows is the vertex
    // colour times it (an HDR gain). A team glow with no diffuse shows the
    // team's colour times the emissive multiplier and the core lighting's
    // HDREmisMultiplier (0.56, `sc2_light_rig.cpp`) instead, which the vertex
    // colour tints after (psmaterial.fx).
    std::vector<std::array<f32, 3>> gains(configs.size(), {1.0f, 1.0f, 1.0f});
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
                constexpr u8 kTeamEmissiveAdd = 4;
                if (diffuse.mode != 0)
                    gains[i] = {diffuse.tint.x, diffuse.tint.x, diffuse.tint.x};
                else if (emissive.mode != 0 && emissive.blendOp == kTeamEmissiveAdd)
                    for (std::size_t c = 0; c < 3; ++c)
                        gains[i][c] = options.team[c] * surf->emissiveMultiplier * 0.56f;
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
    std::vector<rp::sc2::SquirtMemory> clocks(configs.size());
    std::vector<std::unordered_set<u64>> previous(configs.size());
    const Matrix44f view = Matrix44f::identity();
    i32 lastMs = 0;
    for (u32 f = 0; f < options.frames; ++f) {
        Frame frame;
        frame.time = static_cast<f32>(f + 1) * options.dt;
        frame.emitter = options.path.At(frame.time);
        const i32 ms = static_cast<i32>(std::lround(frame.time * 1000.0f));
        ClipRef clip;
        clip.sequence = options.sequence;
        clip.elapsedMs = ms;
        clip.timeMs = length > 0 ? (loops ? ms % length : std::min(ms, length)) : 0;
        clip.loop = loops;
        PoseRequest pose = PoseRequest::OneClip(clip);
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
        frame.layers.resize(emitters.size());
        for (std::size_t k = 0; k < emitters.size(); ++k) {
            emitters[k]->Update(options.dt, 1.0f);
            std::vector<rp::sc2::InspectedParticle> live;
            emitters[k]->InspectBuildSc2(view, live, nullptr);
            LayerFrame& lf = frame.layers[k];
            std::unordered_set<u64> ids;
            for (const rp::sc2::InspectedParticle& p : live) {
                Particle q;
                q.id = (static_cast<u64>(p.slot) << 32) | std::bit_cast<u32>(p.birthTime);
                q.life = p.lifetime;
                q.lifeRatio = p.lifetime > 0.0f ? p.age / p.lifetime : 0.0f;
                const auto set = [&](Stream s, Lanes v) {
                    q.v[static_cast<std::size_t>(s)] = v;
                    q.has |= 1u << static_cast<u32>(s);
                };
                set(Stream::Position, {p.position.x, p.position.y, p.position.z, 0.0f});
                set(Stream::Size, {p.size, 0.0f, 0.0f, 0.0f});
                set(Stream::Color, {p.color[0] * gains[k][0], p.color[1] * gains[k][1],
                                    p.color[2] * gains[k][2], p.color[3]});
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
        rec.frames.push_back(std::move(frame));
    }
    return rec;
}

} // namespace whiteout::flakes::effect_record
