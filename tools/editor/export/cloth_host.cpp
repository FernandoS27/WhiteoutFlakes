// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "cloth_host.h"

#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/physics/cloth_cage.h>

#if defined(WDX_HAS_SNOWBALL)
#include "snowball/cloth.h"
#include "snowball/cloth_cook.h"
#include "snowball/transform.h"
#endif

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace whiteout::flakes {

Vector3f ClothWindAt(f32 strength, f32 headingDegrees, f32 riseDegrees, f32 gusts, f32 gustSpeed, f32 time,
                     f32 oneG) {
    constexpr f32 kRadians = 3.14159265f / 180.0f;
    const f32 heading = headingDegrees * kRadians, rise = riseDegrees * kRadians;
    const Vector3f along{std::cos(rise) * std::cos(heading), std::cos(rise) * std::sin(heading), std::sin(rise)};
    const f32 gust = 1.0f + gusts * std::sin(6.2831853f * gustSpeed * time);
    return along * (strength * gust * oneG * 5.0f);
}

#if defined(WDX_HAS_SNOWBALL)

namespace {

namespace sb = ::snowball;
namespace geom = wem::geom;

/// StarCraft II's world gravity, which `PHCL.gravity` scales (`sc2_cloth.cpp`).
constexpr f32 kSc2Gravity = 8.8f;
/// The warm-up `M3Physics_StepCloth` gives a freshly built cloth.
constexpr f32 kWarmupDt = 0.017000001f;
constexpr i32 kWarmupSteps = 50;
/// The substeps `sc2_cloth.cpp` cuts a frame into, and the frame it caps.
constexpr f32 kMaxSubStep = 1.0f / 240.0f;
constexpr i32 kMaxSubSteps = 8;
constexpr f32 kMaxDt = 0.05f;

/// @p m with its scale divided out, as `Sc2DecomposeBone` reads it: the rows
/// are the basis, so the extraction's column-major basis is their transpose.
sb::ClothSqt SqtOf(const Matrix44f& m) {
    sb::ClothSqt s;
    s.position = sb::Vec4{m.data[3][0], m.data[3][1], m.data[3][2], 0.0f};
    f32 n[3];
    for (int i = 0; i < 3; ++i) {
        n[i] = std::sqrt(m.data[i][0] * m.data[i][0] + m.data[i][1] * m.data[i][1] + m.data[i][2] * m.data[i][2]);
    }
    if (n[0] <= 1.0e-8f || n[1] <= 1.0e-8f || n[2] <= 1.0e-8f) {
        return s;
    }
    f32 r[3][3];
    for (int i = 0; i < 3; ++i) {
        const f32 inv = 1.0f / n[i];
        for (int j = 0; j < 3; ++j) {
            r[j][i] = m.data[i][j] * inv;
        }
    }
    const f32 trace = r[0][0] + r[1][1] + r[2][2];
    sb::Vec4 q{};
    if (trace > 0.0f) {
        const f32 k = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(r[2][1] - r[1][2]) / k, (r[0][2] - r[2][0]) / k, (r[1][0] - r[0][1]) / k, 0.25f * k};
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        const f32 k = std::sqrt(1.0f + r[0][0] - r[1][1] - r[2][2]) * 2.0f;
        q = {0.25f * k, (r[0][1] + r[1][0]) / k, (r[0][2] + r[2][0]) / k, (r[2][1] - r[1][2]) / k};
    } else if (r[1][1] > r[2][2]) {
        const f32 k = std::sqrt(1.0f + r[1][1] - r[0][0] - r[2][2]) * 2.0f;
        q = {(r[0][1] + r[1][0]) / k, 0.25f * k, (r[1][2] + r[2][1]) / k, (r[0][2] - r[2][0]) / k};
    } else {
        const f32 k = std::sqrt(1.0f + r[2][2] - r[0][0] - r[1][1]) * 2.0f;
        q = {(r[0][2] + r[2][0]) / k, (r[1][2] + r[2][1]) / k, 0.25f * k, (r[1][0] - r[0][1]) / k};
    }
    s.rotation = sb::QuatNormalize(q);
    return s;
}

/// Where @p node stands at rest, model space: the frame a record's matrices
/// are in (`edit::RestFrame`).
Matrix44f RestFrame(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size()) {
        return Matrix44f::identity();
    }
    if (tree.rig != wem::RigConvention::PivotRelative) {
        return wem::ToMatrix(tree.worldBind(node));
    }
    Matrix44f frame = Matrix44f::identity();
    frame.data[3][0] = tree.nodes[node].pivot.x;
    frame.data[3][1] = tree.nodes[node].pivot.y;
    frame.data[3][2] = tree.nodes[node].pivot.z;
    return frame;
}

/// The pose @p node skins from, which a cloth is created and pinned on: an
/// explicit bind's own (`M3Physics` creates on IREF), else the rest.
Matrix44f BindFrame(const wem::NodeTree& tree, u32 node) {
    return tree.rig == wem::RigConvention::ExplicitBind && node < tree.size()
               ? Matrix44f::inverse(tree.inverseBindMatrix(node))
               : RestFrame(tree, node);
}

Vector3f RowOf(const Matrix44f& m, int r) {
    return {m.data[r][0], m.data[r][1], m.data[r][2]};
}

f32 Length3(const Vector3f& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

/// A capsule collider in its bone's frame, as `sc2_cloth.cpp`'s `BuildCapsule`
/// places a `PHCC`: @p model is the capsule's model-space frame at rest (its
/// axis +Z), @p inverseBind the bone's. The axis swizzle onto the solver's +X
/// and the crossed row scales are the client's, not slips.
sb::ClothCapsuleDef CapsuleOf(const Matrix44f& model, f32 radius, f32 length, const Matrix44f& inverseBind, i16 bone,
                              f32 friction) {
    const Vector3f r0 = RowOf(model, 0), r1 = RowOf(model, 1), r2 = RowOf(model, 2);
    const f32 nAxis = Length3(r2), nY = Length3(r1), nZ = Length3(r0);
    Matrix44f swizzled = Matrix44f::identity();
    for (std::size_t j = 0; j < 3; ++j) {
        swizzled.data[0][j] = r2.data[j];
        swizzled.data[1][j] = r1.data[j];
        swizzled.data[2][j] = -r0.data[j];
        swizzled.data[3][j] = model.data[3][j];
    }
    const Matrix44f bind = Matrix44f::inverse(inverseBind);
    const Vector3f bindScale{Length3(RowOf(bind, 0)), Length3(RowOf(bind, 1)), Length3(RowOf(bind, 2))};
    const sb::ClothSqt local = SqtOf(swizzled * inverseBind);
    sb::ClothCapsuleDef def;
    def.rotation = local.rotation;
    def.position = sb::Vec4{local.position.x * bindScale.x, local.position.y * bindScale.y,
                            local.position.z * bindScale.z, 0.0f};
    def.scale = sb::Vec4{nAxis, nY, nZ, 1.0f};
    def.radius0 = radius * nAxis;
    def.radius1 = def.radius0;
    def.length = length * nZ;
    def.friction = friction;
    def.bone = bone;
    return def;
}

/// A cloth's tuning onto D4's block, as `sc2_cloth.cpp`'s `ParamsOf` maps a
/// `PHCL`. @p length is the document's metre over StarCraft II's.
sb::ClothParams ParamsOf(const wem::Cloth& c, f32 length) {
    const wem::Sc2ClothParams s = c.sc2.value_or(wem::Sc2ClothParams{});
    sb::ClothParams p;
    p.gravity = sb::Vec4{0.0f, 0.0f, -kSc2Gravity * length, 0.0f} * c.gravityScale;
    p.localWind = sb::Vec4{c.wind.x, c.wind.y, c.wind.z, 0.0f};
    p.teleportFrame = s.tracking;
    p.teleportParent = s.tracking;
    p.stiffness3 = c.stretchStiffness;
    p.stiffness2 = c.bendStiffness;
    p.impulseScale = s.explosionScale;
    p.windGain = s.windScale;
    p.aeroVelocity = s.dragFactor;
    p.lift = s.liftFactor;
    p.drag = c.damping;
    p.lutScale = s.skinOffset * length;
    p.lutExponent = s.skinExponent;
    p.attachStiffness = s.useSkinCollision ? s.skinStiffness : 0.0f;
    p.tetherStiffness = s.sphereStiffness;
    p.capsuleMode = 2;
    p.heightField = false;
    return p;
}

} // namespace

struct ClothHost::Impl {
    struct Piece {
        u32 cloth = 0;
        u32 mesh = 0;
        sb::ClothAsset asset;
        sb::ClothParams params;
        sb::Cloth sim;
        bool live = false;
        /// Its frames read from a recording rather than stepped.
        bool loaded = false;
        /// Particle -> cage vertex, and back.
        std::vector<u32> vertex;
        std::map<u32, u32> particleOf;
        std::vector<Vector3f> rest;
    };
    std::vector<Piece> pieces;
    std::vector<ClothState> states;
    std::vector<sb::ClothSqt> bind, anim, animPrev, animStep;
    std::vector<u32> bones;
    bool created = false;
    /// StarCraft II's and Diablo III's cloth are unaware of the ground, so on
    /// their documents no floor reaches the cloth either: Hope's robe hangs
    /// through it, where a floor piled it up.
    bool floorless = false;

    void Step(f32 dt, const std::vector<sb::ClothSqt>& pose, const sb::ClothWorldPlane* floor) {
        sb::ClothStepInput input;
        input.dt = dt;
        input.bones = pose.data();
        input.boneCount = static_cast<i32>(pose.size());
        input.planes = floor;
        input.planeCount = floor != nullptr ? 1 : 0;
        for (Piece& piece : pieces) {
            if (piece.live) {
                piece.sim.Step(input);
            }
        }
    }

    void Lerp(f32 t) {
        animStep = anim;
        for (const u32 b : bones) {
            const sb::ClothSqt& a = animPrev[b];
            const sb::ClothSqt& c = anim[b];
            const f32 dot = a.rotation.x * c.rotation.x + a.rotation.y * c.rotation.y + a.rotation.z * c.rotation.z +
                            a.rotation.w * c.rotation.w;
            const f32 sign = dot < 0.0f ? -1.0f : 1.0f;
            sb::Vec4 q{a.rotation.x + (c.rotation.x * sign - a.rotation.x) * t,
                       a.rotation.y + (c.rotation.y * sign - a.rotation.y) * t,
                       a.rotation.z + (c.rotation.z * sign - a.rotation.z) * t,
                       a.rotation.w + (c.rotation.w * sign - a.rotation.w) * t};
            const f32 lenSq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
            q = lenSq > 1e-12f ? sb::Vec4{q.x, q.y, q.z, q.w} * (1.0f / std::sqrt(lenSq)) : sb::Vec4{0, 0, 0, 1};
            animStep[b].rotation = q;
            animStep[b].position = a.position + (c.position - a.position) * t;
        }
    }

    void Publish() {
        for (std::size_t i = 0; i < pieces.size() && i < states.size(); ++i) {
            const Piece& piece = pieces[i];
            ClothState& state = states[i];
            state.frames.resize(piece.vertex.size(), Matrix44f::identity());
            if (!piece.live) {
                continue;
            }
            for (std::size_t k = 0; k < piece.vertex.size(); ++k) {
                const sb::ClothFrame& frame = piece.sim.OutputFrame(static_cast<i32>(k));
                Matrix44f m = Matrix44f::identity();
                for (int r = 0; r < 4; ++r) {
                    m.data[r][0] = frame[static_cast<std::size_t>(r)].x;
                    m.data[r][1] = frame[static_cast<std::size_t>(r)].y;
                    m.data[r][2] = frame[static_cast<std::size_t>(r)].z;
                }
                state.frames[k] = m;
            }
        }
    }
};

ClothHost::ClothHost() : impl_(std::make_unique<Impl>()) {}
ClothHost::~ClothHost() = default;

bool ClothHost::Empty() const {
    return impl_->pieces.empty();
}

void ClothHost::Clear() {
    impl_ = std::make_unique<Impl>();
}

std::span<const ClothState> ClothHost::States() const {
    return impl_->states;
}

bool ClothHost::Build(const wem::Document& document, u32 model) {
    Clear();
    if (model >= document.models.size()) {
        return false;
    }
    const wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const wem::Game game = wem::GameOf(document.defaultProfile);
    // StarCraft II's metre is the cloth parameters' own.
    const f32 length = wem::UnitsPerMetre(game) / wem::UnitsPerMetre(wem::Game::StarCraft);
    Impl& impl = *impl_;
    impl.floorless = game == wem::Game::StarCraft || game == wem::Game::Diablo;
    impl.bind.resize(tree.size());
    for (u32 n = 0; n < tree.size(); ++n) {
        impl.bind[n] = SqtOf(BindFrame(tree, n));
    }
    impl.anim = impl.bind;
    std::vector<u8> used(tree.size(), 0);

    for (const wem::Cloth& cloth : owner.physics.cloths) {
        if (cloth.cage.mesh >= owner.meshes.size() ||
            cloth.cage.section >= owner.meshes[cloth.cage.mesh].sections.size()) {
            continue;
        }
        const wem::Mesh& mesh = owner.meshes[cloth.cage.mesh];
        const geom::FaceSet& set = mesh.faceSet();
        const std::span<const u32> sections = mesh.faceSections();
        const std::span<const Vector3f> positions =
            mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const std::span<const u8> movable = mesh.attributes.get<u8>(geom::names::kClothMovable, geom::Domain::Vertex);
        // The cage's vertices in their own order, and its triangles.
        std::vector<std::size_t> firstCorner(set.faceValence.size());
        std::set<u32> cage;
        for (std::size_t f = 0, corner = 0; f < set.faceValence.size(); corner += set.faceValence[f], ++f) {
            firstCorner[f] = corner;
            if (f < sections.size() && sections[f] == cloth.cage.section) {
                for (u32 k = 0; k < set.faceValence[f]; ++k) {
                    cage.insert(set.cornerVertex[corner + k]);
                }
            }
        }
        if (cage.size() < 3) {
            continue;
        }
        const std::vector<u32> vertices(cage.begin(), cage.end());
        std::map<u32, i32> local;
        for (u32 i = 0; i < vertices.size(); ++i) {
            local[vertices[i]] = static_cast<i32>(i);
        }

        sb::ClothMesh cooked;
        cooked.boneMap.assign(tree.size(), i16{-1});
        // The cloth's own bones: every one an anchor or a collider names.
        const auto useBone = [&](u32 bone) {
            if (bone >= tree.size()) {
                return i16{-1};
            }
            if (cooked.boneMap[bone] < 0) {
                cooked.boneMap[bone] = static_cast<i16>(cooked.bind.size());
                cooked.bind.push_back(impl.bind[bone]);
                used[bone] = 1;
            }
            return cooked.boneMap[bone];
        };
        // Bones are numbered in skeleton order, as the PHCL build numbers them.
        std::vector<u8> named(tree.size(), 0);
        for (const u32 v : vertices) {
            if (v < mesh.skin.vertexCount()) {
                for (const geom::Influence& influence : mesh.skin.forVertex(v)) {
                    if (influence.bone < named.size() && influence.weight > 0.0f) {
                        named[influence.bone] = 1;
                    }
                }
            }
        }
        for (const u32 id : cloth.colliders) {
            if (const wem::ClothCollider* collider = owner.physics.collider(id); collider && collider->node < named.size()) {
                named[collider->node] = 1;
            }
        }
        for (u32 b = 0; b < named.size(); ++b) {
            if (named[b] != 0) {
                useBone(b);
            }
        }
        if (cooked.bind.empty()) {
            cooked.boneMap.clear();
        }

        cooked.vertices.resize(vertices.size());
        for (u32 i = 0; i < vertices.size(); ++i) {
            const u32 v = vertices[i];
            sb::ClothMeshVertex& out = cooked.vertices[i];
            out.position = sb::Vec4{positions[v].x, positions[v].y, positions[v].z, 0.0f};
            out.pinned = v < movable.size() && movable[v] == 0;
            std::vector<geom::Influence> skin;
            if (v < mesh.skin.vertexCount()) {
                const std::span<const geom::Influence> influences = mesh.skin.forVertex(v);
                skin.assign(influences.begin(), influences.end());
            }
            if (skin.size() > 4) {
                skin.resize(4);
            }
            f32 lanes[4] = {}, sum = 0.0f;
            for (std::size_t k = 0; k < skin.size(); ++k) {
                const bool live = skin[k].weight > 0.0f && skin[k].bone < tree.size() && !cooked.boneMap.empty();
                out.bones[k] = live ? cooked.boneMap[skin[k].bone] : i16{0};
                lanes[k] = live ? skin[k].weight : 0.0f;
                sum += lanes[k];
            }
            // Normalised, as the PHCL build normalises its byte weights; a
            // particle no bone holds is left free rather than pinned to nothing.
            if (sum > 0.0f) {
                const f32 inv = 1.0f / sum;
                out.weights = sb::Vec4{lanes[0] * inv, lanes[1] * inv, lanes[2] * inv, lanes[3] * inv};
            } else {
                out.pinned = false;
            }
        }
        for (std::size_t f = 0; f < set.faceValence.size(); ++f) {
            if (f >= sections.size() || sections[f] != cloth.cage.section) {
                continue;
            }
            const std::span<const u32> row = mesh.triangulation.row(static_cast<u32>(f));
            if (row.size() >= 3) {
                for (std::size_t k = 0; k + 2 < row.size(); k += 3) {
                    cooked.triangles.push_back({local[row[k]], local[row[k + 1]], local[row[k + 2]]});
                }
            } else {
                for (u32 k = 1; k + 1 < set.faceValence[f]; ++k) {
                    cooked.triangles.push_back({local[set.cornerVertex[firstCorner[f]]],
                                                local[set.cornerVertex[firstCorner[f] + k]],
                                                local[set.cornerVertex[firstCorner[f] + k + 1]]});
                }
            }
        }
        for (const u32 id : cloth.colliders) {
            const wem::ClothCollider* collider = owner.physics.collider(id);
            if (collider == nullptr || collider->kind != wem::ClothColliderKind::Capsule) {
                continue;
            }
            const Matrix44f bind = RestFrame(tree, collider->node);
            const i16 bone = collider->node < tree.size() ? static_cast<i16>(collider->node) : i16{-1};
            cooked.capsules.push_back(CapsuleOf(collider->transform * bind, collider->radius, collider->length,
                                                Matrix44f::inverse(bind), bone, cloth.friction));
        }
        cooked.density = std::isfinite(cloth.density) && cloth.density > 0.0f ? cloth.density : 1.0f;

        sb::ClothCooked out;
        if (!sb::CookCloth(cooked, out)) {
            continue;
        }
        Impl::Piece& piece = impl.pieces.emplace_back();
        piece.cloth = cloth.id;
        piece.mesh = cloth.cage.mesh;
        piece.asset = std::move(out.asset);
        piece.params = ParamsOf(cloth, length);
        piece.vertex.resize(static_cast<std::size_t>(piece.asset.count));
        for (u32 i = 0; i < vertices.size(); ++i) {
            const i32 particle = out.particleOf[i];
            if (particle >= 0 && particle < piece.asset.count) {
                piece.vertex[static_cast<std::size_t>(particle)] = vertices[i];
                piece.particleOf[vertices[i]] = static_cast<u32>(particle);
            }
        }
        piece.rest.resize(piece.vertex.size());
        for (std::size_t k = 0; k < piece.rest.size(); ++k) {
            const sb::Vec4& r = piece.asset.rest[k];
            piece.rest[k] = {r.x, r.y, r.z};
        }
        ClothState& state = impl.states.emplace_back();
        state.cloth = piece.cloth;
        state.mesh = piece.mesh;
        state.vertex = piece.vertex;
        state.rest = piece.rest;
    }
    for (u32 b = 0; b < used.size(); ++b) {
        if (used[b] != 0) {
            impl.bones.push_back(b);
        }
    }
    return !impl.pieces.empty();
}

void ClothHost::Step(std::span<const Matrix44f> frames, f32 dt, const ClothWorld& world, bool exact) {
    Impl& impl = *impl_;
    if (impl.pieces.empty()) {
        return;
    }
    for (const u32 b : impl.bones) {
        if (b < frames.size()) {
            impl.anim[b] = SqtOf(frames[b]);
        }
    }
    sb::ClothWorldPlane plane;
    const bool floored = world.floor.has_value() && !impl.floorless;
    if (floored) {
        plane.position = plane.prevPosition = sb::Vec4{0.0f, 0.0f, *world.floor, 0.0f};
    }
    const sb::ClothWorldPlane* floor = floored ? &plane : nullptr;
    const sb::Vec4 wind{world.wind.x, world.wind.y, world.wind.z, 0.0f};
    for (Impl::Piece& piece : impl.pieces) {
        if (!impl.created) {
            // Created on the rest pose, where the cooked mesh is.
            piece.live = piece.sim.Create(piece.asset, sb::ClothSqt{}, impl.bind.data(), piece.params) &&
                         piece.sim.ParticleCount() == piece.asset.count;
        }
        if (!piece.live) {
            continue;
        }
        if (world.wind.x != 0.0f || world.wind.y != 0.0f || world.wind.z != 0.0f) {
            piece.sim.SetWind(piece.params.localWind, wind);
        }
        for (const ClothWorld::Blast& blast : world.blasts) {
            piece.sim.ApplyImpulse(sb::Vec4{blast.centre.x, blast.centre.y, blast.centre.z, 0.0f}, blast.radius,
                                   blast.strength);
        }
    }
    if (!impl.created) {
        // Warmed up on the pose of the first call, the first step a teleport
        // from the rest pose, so the cloth enters hanging (`M3Physics_StepCloth`).
        impl.created = true;
        for (Impl::Piece& piece : impl.pieces) {
            if (piece.live) {
                piece.sim.ForceTeleport();
            }
        }
        for (i32 s = 0; s < kWarmupSteps; ++s) {
            impl.Step(kWarmupDt, impl.anim, floor);
        }
        impl.animPrev = impl.anim;
        impl.Publish();
        return;
    }
    const f32 frame = exact ? dt : std::min(dt, kMaxDt);
    if (frame > 0.0f) {
        i32 steps = 1;
        if (!exact && frame > kMaxSubStep && impl.animPrev.size() == impl.anim.size()) {
            steps = std::min(static_cast<i32>(std::ceil(frame / kMaxSubStep)), kMaxSubSteps);
        }
        const f32 sub = frame / static_cast<f32>(steps);
        for (i32 s = 1; s <= steps; ++s) {
            // The colliders move between substeps: the bones are walked from
            // the last call's pose to this one.
            if (steps > 1) {
                impl.Lerp(static_cast<f32>(s) / static_cast<f32>(steps));
                impl.Step(sub, impl.animStep, floor);
            } else {
                impl.Step(sub, impl.anim, floor);
            }
        }
    }
    impl.animPrev = impl.anim;
    impl.Publish();
}

bool ClothHost::Load(const wem::BakeRun& run, u32 step) {
    const wem::ClothParticleFrame* frames = run.clothFramesAt(step);
    if (frames == nullptr || run.clothParticles.size() != run.cloths.size()) {
        return false;
    }
    std::size_t first = 0;
    for (std::size_t c = 0; c < run.cloths.size(); ++c) {
        const u32 count = run.clothParticles[c];
        for (std::size_t i = 0; i < impl_->pieces.size() && i < impl_->states.size(); ++i) {
            ClothState& state = impl_->states[i];
            if (state.cloth != run.cloths[c] || state.vertex.size() != count) {
                continue;
            }
            state.frames.resize(count);
            for (u32 k = 0; k < count; ++k) {
                const wem::ClothParticleFrame& p = frames[first + k];
                wem::Transform placed;
                placed.translation = p.position;
                placed.rotation = p.rotation;
                state.frames[k] = wem::ToMatrix(placed);
            }
            impl_->pieces[i].loaded = true;
        }
        first += count;
    }
    return true;
}

std::vector<ClothHost::Skinned> ClothHost::Skin(const wem::Document& document, u32 model,
                                                std::span<const u8> active) const {
    std::vector<Skinned> out;
    if (model >= document.models.size()) {
        return out;
    }
    const wem::Model& owner = document.models[model];
    for (std::size_t i = 0; i < impl_->pieces.size(); ++i) {
        const Impl::Piece& piece = impl_->pieces[i];
        if (!(piece.live || piece.loaded) || (i < active.size() && active[i] == 0) || i >= impl_->states.size()) {
            continue;
        }
        const wem::Cloth* cloth = owner.physics.cloth(piece.cloth);
        if (cloth == nullptr || piece.mesh >= owner.meshes.size()) {
            continue;
        }
        const wem::Mesh& mesh = owner.meshes[piece.mesh];
        const std::span<const Vector3f> positions =
            mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto lanes = mesh.attributes.get<std::array<u32, 4>>(geom::names::kClothBindVertex, geom::Domain::Vertex);
        const auto weights =
            mesh.attributes.get<std::array<f32, 4>>(geom::names::kClothBindWeight, geom::Domain::Vertex);
        const std::vector<Matrix44f>& frames = impl_->states[i].frames;
        Skinned& skinned = out.emplace_back();
        skinned.mesh = piece.mesh;
        std::set<u32> drawn;
        const geom::FaceSet& set = mesh.faceSet();
        const std::span<const u32> sections = mesh.faceSections();
        for (const wem::ClothBinding& binding : cloth->bindings) {
            for (std::size_t f = 0, corner = 0; f < set.faceValence.size(); corner += set.faceValence[f], ++f) {
                if (f < sections.size() && sections[f] == binding.section.section) {
                    for (u32 k = 0; k < set.faceValence[f]; ++k) {
                        drawn.insert(set.cornerVertex[corner + k]);
                    }
                }
            }
        }
        for (const u32 v : drawn) {
            if (v >= lanes.size() || v >= weights.size() || v >= positions.size() || lanes[v][0] == geom::kInvalidId) {
                continue;
            }
            // StarCraft II's formula: each lane's particle takes its rest off
            // and puts its live frame on.
            Vector3f at{0, 0, 0};
            Matrix44f turn = Matrix44f::identity();
            for (auto& row : turn.data) {
                for (f32& value : row) {
                    value = 0.0f;
                }
            }
            f32 sum = 0.0f;
            for (u32 k = 0; k < 4; ++k) {
                const auto found = lanes[v][k] == geom::kInvalidId ? piece.particleOf.end()
                                                                    : piece.particleOf.find(lanes[v][k]);
                if (found == piece.particleOf.end() || !(weights[v][k] > 0.0f)) {
                    continue;
                }
                const u32 p = found->second;
                const Matrix44f& m = frames[p];
                const Vector3f d = positions[v] - piece.rest[p];
                const Vector3f moved{d.x * m.data[0][0] + d.y * m.data[1][0] + d.z * m.data[2][0] + m.data[3][0],
                                     d.x * m.data[0][1] + d.y * m.data[1][1] + d.z * m.data[2][1] + m.data[3][1],
                                     d.x * m.data[0][2] + d.y * m.data[1][2] + d.z * m.data[2][2] + m.data[3][2]};
                at = at + moved * weights[v][k];
                for (int r = 0; r < 3; ++r) {
                    for (int c = 0; c < 3; ++c) {
                        turn.data[r][c] += m.data[r][c] * weights[v][k];
                    }
                }
                sum += weights[v][k];
            }
            if (sum <= 0.0f) {
                continue;
            }
            turn.data[3][3] = 1.0f;
            skinned.vertices.push_back(v);
            skinned.positions.push_back(at / sum);
            skinned.rotations.push_back(turn);
        }
    }
    return out;
}

#else

struct ClothHost::Impl {
    std::vector<ClothState> states;
};

ClothHost::ClothHost() : impl_(std::make_unique<Impl>()) {}
ClothHost::~ClothHost() = default;
bool ClothHost::Build(const wem::Document&, u32) {
    return false;
}
bool ClothHost::Empty() const {
    return true;
}
void ClothHost::Clear() {}
void ClothHost::Step(std::span<const Matrix44f>, f32, const ClothWorld&, bool) {}
std::span<const ClothState> ClothHost::States() const {
    return impl_->states;
}
bool ClothHost::Load(const wem::BakeRun&, u32) {
    return false;
}
std::vector<ClothHost::Skinned> ClothHost::Skin(const wem::Document&, u32, std::span<const u8>) const {
    return {};
}

#endif

} // namespace whiteout::flakes
