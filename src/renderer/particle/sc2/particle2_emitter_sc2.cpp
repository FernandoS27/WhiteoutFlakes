#include "renderer/particle/base/particle2_emitter.h"

// ============================================================================
// Emitter2's StarCraft II touch points: everything that reads or writes `sc2_`
// (null for every other family) — describe, rewind, ApplyState, the public
// touch points, the tick and the quad build — so the WC3/WoW loop in
// particle2_emitter.cpp stays free of the runtime. SC2_PARTICLE_DESIGN.md §13.
// ============================================================================

#include "renderer/particle/output/particle_geometry.h"
#include "renderer/particle/sc2/sc2_runtime.h"
#include "renderer/particle/sc2/sc2_tick.h"
#include "renderer/sc2/sc2_screen_particles.h"
#include "renderer/sc2/sc2_world_vertex.h"

#include <algorithm>

namespace whiteout::flakes::renderer::particle {

void Emitter2::DescribeSc2() {
    // A new desc on a live runtime keeps its elements, as a WC3 pool keeps its
    // particles across a respawn that keeps state, unless its cap moved: the
    // pool is sized once per cap.
    const bool keep = sc2_ && sc2_->store.Capacity() == desc_->sc2.emit.maxParticles;
    if (!sc2_)
        sc2_ = std::make_unique<sc2::Runtime>();
    if (keep)
        sc2_->Derive(desc_->sc2);
    else
        sc2_->Arm(desc_->sc2);
    // The emission slots too, before anything can owe one a burst: the
    // actor layer's first crossing arrives ahead of the first tick, and a
    // burst queued on a slot that does not exist yet is dropped. Kept slots
    // keep their carry.
    const usize slots = (std::max)(usize{1}, desc_->sc2.emit.slotBones.size());
    if (!keep || sc2_->slots.size() != slots)
        sc2_->slots.assign(slots, sc2::Runtime::Slot{});
    // The model-particle side state, with the store it indexes.
    sc2_->host = this;
    sc2_->pending = sc2PendingList_ ? sc2PendingList_ : &sc2_->ownPending;
    const usize models =
        desc_->sc2.Has(ParticleFlag::ModelParticles) ? sc2_->store.Capacity() : 0u;
    if (!keep || sc2_->hasModel.size() != models) {
        sc2_->hasModel.assign(models, 0);
        sc2_->modelPath.assign(models, 0);
        sc2_->modelPose.assign(models, sc2::ModelPose{});
        sc2_->modelDeaths.clear();
    }
    // The triangle table is the desc's regions over the mesh, so a new desc
    // rebuilds it on the next tick.
    sc2_->meshTrianglesOf = nullptr;
}

void Emitter2::RefreshMeshTrianglesSc2() {
    const EmitMesh* mesh = surface_.mesh.get();
    if (mesh == sc2_->meshTrianglesOf)
        return;
    sc2_->meshTrianglesOf = mesh;
    // The emitter's slot of retail's per-emitter-region table: the triangles of
    // the regions this `PAR_` names. The mesh has one sub per region of the
    // division, so a region id indexes it with no remap.
    sc2_->meshTriangles.clear();
    if (!mesh)
        return;
    for (const i32 region : desc_->sc2.emit.shapeRegions) {
        if (region < 0 || static_cast<usize>(region) >= mesh->subs.size())
            continue;
        const EmitMesh::SubMesh& sub = mesh->subs[static_cast<usize>(region)];
        for (u32 t = 0; t < sub.triCount; ++t)
            sc2_->meshTriangles.push_back({(sub.firstTri + t) * 3u, 0u});
    }
}

void Emitter2::RewindSc2() {
    // A model particle's child actor is released through the death hook
    // too, and one still waiting for its model has nothing to release —
    // it simply leaves the pending list.
    for (i32 node = sc2_->store.list.head; node >= 0;
         node = sc2_->store.list.next[static_cast<usize>(node)]) {
        if (static_cast<usize>(node) < sc2_->hasModel.size() &&
            sc2_->hasModel[static_cast<usize>(node)] != 0)
            OnParticleDied(static_cast<u32>(node));
    }
    std::fill(sc2_->hasModel.begin(), sc2_->hasModel.end(), u8{0});
    sc2_->modelDeaths.clear();
    if (sc2_->pending) {
        std::erase_if(*sc2_->pending, [rt = sc2_.get()](const sc2::PendingModel& entry) {
            return entry.runtime == rt;
        });
    }
    sc2_->Rearm(desc_->sc2);
}

// ---- the dialect-neutral SC2 surface -------------------------------------
// Each of these is a no-op while `sc2_` is null. That is not defensive: the
// service and the actor layer call them on every emitter they hold without
// asking what it is, which is the whole point of putting them on the base.

void Emitter2::QueueSpawnRequest(const sc2::SpawnRequest& req) {
    if (!sc2_)
        return;
    // Retail drops past the cap rather than growing the queue, and a dropped
    // request is a particle that never spawns — reproduce the loss.
    sc2::QueueSpawnRequest(sc2_->inbox, req);
}

void Emitter2::DrainSpawnRequests(std::vector<sc2::RoutedSpawnRequest>& out) {
    if (!sc2_ || sc2_->outbox.empty())
        return;
    out.insert(out.end(), sc2_->outbox.begin(), sc2_->outbox.end());
    sc2_->outbox.clear();
}

void Emitter2::QueueBurst(u32 slot, u32 count) {
    if (!sc2_ || slot >= sc2_->slots.size())
        return;
    sc2_->slots[slot].burst += count;
}

void Emitter2::SetActiveSequenceSc2(i32 sequence) {
    if (sc2_)
        sc2::NoteActiveSequence(*sc2_, desc_->sc2, sequence);
}

void Emitter2::SetPlayerSpeedSc2(f32 speed) {
    if (sc2_)
        sc2_->playerSpeed = speed;
}

void Emitter2::AttachPendingListSc2(sc2::PendingModels* list) {
    sc2PendingList_ = list;
    if (sc2_)
        sc2_->pending = list ? list : &sc2_->ownPending;
}

void Emitter2::ServicePendingModelSc2(i32 node) {
    if (!sc2_ || node < 0 || static_cast<usize>(node) >= sc2_->hasModel.size())
        return;
    const usize n = static_cast<usize>(node);
    const sc2::SpawnedElement& e = sc2_->store.elements[n];
    const bool randomDirection = desc_->sc2.Has(sc2::RotationBit::RandomDirection);
    sc2::PendingDraw draw;
    if (!sc2::PendingSpawnDraw(sc2_->rng, e.deathTime, sc2_->clock.emitterTime,
                             static_cast<u32>(desc_->childModelPaths.size()), randomDirection,
                             draw))
        return;
    sc2_->modelPath[n] = draw.pathIndex;
    if (draw.hasDirection) {
        // Into the lane the quad path calls `gpuVelocity`, with its inverse
        // mass zeroed in the same block — where retail writes it, and where a
        // type-3 pose reads its spin axis back.
        sc2::GpuVertex& v = sc2_->store.vertices[n];
        v.velocity[0] = draw.direction.x;
        v.velocity[1] = draw.direction.y;
        v.velocity[2] = draw.direction.z;
        v.invMass = 0.0f;
    }
    sc2_->hasModel[n] = 1;
    sc2_->modelPose[n] = sc2::PoseModelParticle(
        *sc2_, desc_->sc2, sc2::FromHostSpace(placement_.modelToWorld, sc2_->actorWorldScale), node,
        sc2_->clock.emitterTime);
    OnParticleBorn(static_cast<u32>(node));
}

void Emitter2::ApplyFrameSc2(
    const model::FrameState::ParticleFrameState::Sc2ParticleFrame& frame) {
    // The whole `PAR_` sample set, copied once. Every EMIT and SPAWN input the
    // tick builds is read out of it, so a stage never reaches back into the
    // frame state and the tick can be driven from a test without one.
    sc2_->frame = frame;
    // A Bezier channel's control point, out of this frame's fresh samples.
    sc2::ConvertBezierKeys(sc2_->frame, desc_->sc2);
}

void Emitter2::SetSceneSc2(const Matrix44f& worldToView, f32 actorWorldScale) {
    if (!sc2_)
        return;
    const sc2::QuadCamera cam = sc2::CameraFromView(worldToView);
    // Retail's three camera rows are right, view direction, up; the pose's
    // type-0 basis is exactly them, so a model's +Y looks away from the eye
    // and its SC2 front, −Y, faces it.
    sc2_->camera = {cam.billboardRight, cam.direction, cam.billboardUp};
    sc2_->actorWorldScale = sc2::HostScale(actorWorldScale);
}

void Emitter2::SetWorldSc2(f32 gravityScale, i32 quality) {
    if (!sc2_)
        return;
    sc2_->worldGravityScale = gravityScale;
    sc2_->quality = quality;
}

void Emitter2::SetForceFieldsSc2(std::span<const renderer::sc2::ForceFieldInstance> model,
                                 std::span<const renderer::sc2::ForceFieldInstance* const> world) {
    if (!sc2_)
        return;
    sc2_->modelFields = model;
    sc2_->worldFields = world;
}

void Emitter2::TickSc2(f32 elapsed, f32 emissionScaler) {
    if (elapsed < 0.0f)
        elapsed = 0.0f;

    sc2::TickFrame f;
    // Milliseconds as an integer, because the time scale multiplies it while it
    // still is one — which is where a negative scale stops being a small
    // backwards step and becomes a 4.29-billion-ms one (RE §5.1). The fraction
    // carries, as the game's millisecond clock does: a 60 Hz host alternates
    // 16 and 17 ms instead of running 17 and two percent fast.
    const f32 ms = elapsed * renderer::sc2::kMsPerSec + sc2_->msCarry;
    f.dtMs = static_cast<i32>(ms);
    sc2_->msCarry = ms - static_cast<f32>(f.dtMs);
    sc2_->wallMs += f.dtMs;
    f.nowMs = sc2_->wallMs;
    f.frameIndex = ++sc2_->frameIndex;
    f.timeScale = sc2_->playerSpeed;
    // One speed drives every player of a viewer actor, so the rate's player
    // and `Tick`'s are the same one.
    f.playerTimeScale = sc2_->playerSpeed;
    f.emissionScaler = emissionScaler;
    f.modelPaused = false;
    f.quality = sc2_->quality;
    f.worldGravityScale = sc2_->worldGravityScale;
    // The game's emission scale (`Model_Set*EmissionScale`), which a viewer
    // never sets — not `placement_.unitScale`. The world scale is already in the world
    // matrix, so feeding it here multiplied every count and every shape extent
    // by 100 (design §8).
    f.elemScaleX = 1.0f;
    f.worldMatrix = placement_.modelToWorld;
    f.boneMatrix = placement_.modelToWorld;
    f.worldPos = placement_.worldPos;
    // Renderer units per SC2 unit, which the tick takes off every host-space
    // input so the runtime runs in SC2 units; BUILD puts it back.
    f.hostScale = sc2_->actorWorldScale;
    f.surface = &surface_;
    if (desc_->sc2.motion.windMultiplier != 0.0f) {
        // The game adds it to the position as it stands, so a local emitter's
        // turns with its bone.
        f.wind = renderer::sc2::SceneWind(f.nowMs);
        if (desc_->sc2.emit.worldSpace)
            f.wind = CoordinateSystem::ConvertDirection(CoordSpace::Sc2, CoordinateSystem::Default(), f.wind);
    }
    RefreshMeshTrianglesSc2();

    sc2::TickEmitter(*sc2_, desc_->sc2, f);

    // The children whose particles died holding one, in the order they died.
    for (const i32 node : sc2_->modelDeaths)
        OnParticleDied(static_cast<u32>(node));
    sc2_->modelDeaths.clear();

    // Not registered with a service, so nobody else walks this emitter's
    // pending models: it does, once its own frame is done.
    if (sc2_->pending == &sc2_->ownPending) {
        for (usize i = 0; i < sc2_->ownPending.size(); ++i)
            ServicePendingModelSc2(sc2_->ownPending[i].node);
        sc2_->ownPending.clear();
    }
}

namespace {

/// What the SC2 build draws with for one camera: the shader's flags, the order
/// and the camera in SC2 units.
struct Sc2Draw {
    sc2::QuadFlags flags;
    sc2::SortKey sort = sc2::SortKey::None;
    sc2::QuadCamera camera;
    bool reverse = false;
    f32 hostScale = 1.0f;
};

/// The build's setup for @p worldToView, its batch row written into @p row.
Sc2Draw PrepareSc2Draw(const Emitter2& e, const Matrix44f& worldToView, sc2::QuadBatch& row,
                       bool parallelView = false) {
    const sc2::Runtime& runtime = *e.InspectSc2();
    const sc2::EmitterDesc& desc = e.Desc().sc2;
    Sc2Draw d;
    // The runtime's space: the transform without the host's world scale, as the
    // tick handed it to the simulation. The corners go back into the host's.
    d.hostScale = sc2::HostScale(runtime.actorWorldScale);
    sc2::BatchFrame frame;
    frame.world = sc2::Mat16(sc2::FromHostSpace(e.ModelToWorld(), d.hostScale));
    frame.emitterTime = runtime.clock.emitterTime;
    // No model-instancing node: `b_useModelInstancing` is a render-context
    // capability we do not turn on, so the instance transform stays identity.
    sc2::WriteQuadBatch(row, sc2::BatchDescFrom(desc), frame);

    // Both UV arms are per texture SLOT and live on the MATERIAL, not on
    // `PAR_`. The flipbook one is resolved at load into the desc (any layer
    // mapping 6); the world vertex carries the flipbook cell, the plain corner
    // UV and the random offset (LAYR 0x2000) side by side, and each layer
    // picks its own in the shader. The `renderer::Vertex` fallback keeps one.
    d.flags = sc2::QuadFlagsFrom(desc, desc.look.flipbookUv, false);
    d.sort = !desc.Has(ParticleFlag::Sort)         ? sc2::SortKey::None
           : desc.Has(ParticleFlag::SortHeight) ? sc2::SortKey::Height
                                                : sc2::SortKey::Depth;
    // The eye into SC2 units with everything else; the directions carry no scale.
    d.camera = sc2::CameraFromView(worldToView);
    d.camera.parallel = parallelView;
    if (d.hostScale != 1.0f)
        d.camera.eye = {d.camera.eye.x / d.hostScale, d.camera.eye.y / d.hostScale, d.camera.eye.z / d.hostScale};
    d.reverse = desc.Has(ParticleFlag::SortReverse);
    return d;
}

} // namespace

i32 Emitter2::BuildGeometrySc2(const Emitter2& e, const BuildGeometryInput& in,
                               std::vector<Vertex>& out) {
    if (!in.worldToView || e.sc2_->store.AliveCount() == 0)
        return 0;
    const std::size_t start = out.size();
    const Sc2Draw d = PrepareSc2Draw(e, *in.worldToView, e.sc2_->batch, in.parallelView);
    if (in.sc2) {
        const std::size_t first = in.sc2->size();
        sc2::BuildQuads(e.sc2_->store, e.sc2_->batch, d.camera, d.flags, d.reverse, *in.sc2, d.sort,
                        d.hostScale);
        return static_cast<i32>(in.sc2->size() - first);
    }
    sc2::BuildQuads(e.sc2_->store, e.sc2_->batch, d.camera, d.flags, d.reverse, out, d.sort, d.hostScale);
    return static_cast<i32>(out.size() - start);
}

renderer::sc2::Sc2ScreenLayer Emitter2::ScreenSpaceSc2(renderer::sc2::Sc2ScreenItem& item) const {
    using renderer::sc2::Sc2ScreenLayer;
    if (!sc2_)
        return Sc2ScreenLayer::None;
    // Bit 29 is tested first (`CParticleSystem::Draw`, 0x102931E24).
    const sc2::EmitterDesc& desc = Desc().sc2;
    const Sc2ScreenLayer layer = desc.Has(sc2::ParBit::ScreenSpace)        ? Sc2ScreenLayer::Threshold
                                 : desc.Has(sc2::ParBit::ScreenSpaceFog) ? Sc2ScreenLayer::Texture
                                                                         : Sc2ScreenLayer::None;
    if (layer == Sc2ScreenLayer::None)
        return layer;
    const auto& f = sc2_->frame;
    item = {};
    item.alphaThreshold = f.alphaThreshold;
    item.lit = desc.Has(ParticleFlag::LitParts);
    item.uvOffset = f.screenUvOffset;
    item.uvAngle = f.screenUvAngle;
    item.uvTiling = f.screenUvTiling;
    return layer;
}

bool Emitter2::GroundOrientedSc2() const {
    return sc2_ && sc2::InstanceTypeOf(Desc().sc2.look.instanceType) == sc2::InstanceType::TerrainOriented;
}

void Emitter2::InspectBuildSc2(const Matrix44f& worldToView, std::vector<sc2::InspectedParticle>& particles,
                               std::vector<Vertex>* quads, std::vector<Vector3f>* paths) const {
    particles.clear();
    if (paths)
        paths->clear();
    if (!sc2_)
        return;
    sc2::QuadBatch row = sc2_->batch;
    const Sc2Draw d = PrepareSc2Draw(*this, worldToView, row);
    const sc2::ParticleStore& store = sc2_->store;
    std::vector<i32> order;
    sc2::DrawOrder(store, d.camera, d.reverse, d.sort, order);
    particles.reserve(order.size());
    for (const i32 node : order) {
        const usize n = static_cast<usize>(node);
        if (n >= store.vertices.size() || n >= store.elements.size())
            continue;
        const sc2::QuadInput input = sc2::QuadInputFrom(store.vertices[n]);
        const sc2::ResolvedElement r = sc2::Sc2ResolveElement(input, row, d.flags);
        const sc2::SpawnedElement& element = store.elements[n];
        sc2::InspectedParticle p;
        p.position = {r.position.x * d.hostScale, r.position.y * d.hostScale, r.position.z * d.hostScale};
        p.velocity = element.velocity;
        p.spawnOrigin = element.spawnOrigin;
        p.age = row.systemTime - input.birthTime;
        p.lifetime = input.deathTime - input.birthTime;
        p.size = r.size * d.hostScale;
        p.angle = r.angle;
        p.color = r.color;
        p.cell = sc2::FlipbookCell(input, r.age, row, d.flags);
        p.slot = static_cast<u32>(n);
        p.birthTime = input.birthTime;
        p.element = element.position;
        p.orientVec = element.orientVec;
        // The pending walk's random axis rides in the vertex's velocity lanes.
        p.spinAxis = {store.vertices[n].velocity[0], store.vertices[n].velocity[1], store.vertices[n].velocity[2]};
        if (n < sc2_->modelPose.size())
            p.instance = sc2::ModelPoseMatrix(sc2_->modelPose[n]);
        if (sc2_->fields.count != 0) {
            Vector3f velocity = element.velocity;
            renderer::sc2::ApplyForceFields(sc2_->fields.Active(), element.position, velocity, p.force,
                                            1.0f / 60.0f, element.invMass);
        }
        particles.push_back(p);
        if (paths && d.flags.proceduralPosition) {
            // The same step at later clocks: where the build will draw it.
            sc2::QuadBatch at = row;
            for (usize k = 0; k < sc2::kInspectPathSamples; ++k) {
                const f32 u = static_cast<f32>(k) / static_cast<f32>(sc2::kInspectPathSamples - 1);
                at.systemTime = input.birthTime + (input.deathTime - input.birthTime) * u;
                const Vector3f s = sc2::Sc2ResolveElement(input, at, d.flags).position;
                paths->push_back({s.x * d.hostScale, s.y * d.hostScale, s.z * d.hostScale});
            }
        }
    }
    if (quads)
        sc2::BuildQuads(store, row, d.camera, d.flags, d.reverse, *quads, d.sort, d.hostScale);
}

} // namespace whiteout::flakes::renderer::particle
