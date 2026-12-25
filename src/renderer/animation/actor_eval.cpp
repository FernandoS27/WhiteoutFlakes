// ============================================================================
// Actor evaluation — lifted out of RenderService.
//
// EvaluateAndApply / ApplyFrameState are conceptually per-actor: an actor owns
// its animation source, its bone matrices, and its event/particle/ribbon/
// attachment state. The renderer-wide context (camera position, scene clock,
// reference services) flows in through ActorEvalContext rather than a
// back-pointer to RenderService. Multiple actors with independent animations
// can be evaluated in any order; the caller is responsible for serializing
// against rendering.
// ============================================================================

#include "animation/actor_eval_context.h"
#include "animation/anim_math.h"
#include "constants.h"
#include "corn_effects/corn_effects_emitter.h"
#include "corn_effects/corn_effects_service.h"
#include "effects/spn_spawner.h"
#include "model/model_instance.h"
#include "model/model_template.h"
#include "renderer/particle/base/child_model_emitter.h"
#if WDX_ENABLE_D3
#include "renderer/particle/d3/d3_emitter.h"
#endif
#if WDX_ENABLE_D4
#include "renderer/effects/d4_actor_effects.h"
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/particle/d4/d4_rope.h"
#include "renderer/particle/d4/d4_trail.h"
#endif
#include "effects/splat_service.h"
#include "renderer/particle/base/rnd_seed.h"
#include "renderer/particle/particle_service.h"
#include "renderer/particle/sc2/sc2_compose.h"
#include "renderer/particle/sc2/sc2_tick.h"
#include "renderer/sc2/sc2_force_field.h"
#include "renderer/sc2/sc2_projector_life.h"
#include "ribbon/ribbon_frame_state.h"
#include "ribbon/ribbon_service.h"
#include "scene_manager.h"
#include "whiteout/flakes/model_types.h"
#include "whiteout/flakes/sound_emitter.h"
#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/coordinate_system.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::model {

using namespace ::whiteout::flakes::renderer::animation;
using namespace ::whiteout::flakes::renderer::effects;

namespace {

// Upload the actor's world-space bone matrices into its skinning palette.
// (Billboarding is applied in MdxHierarchy::Evaluate so it propagates to children.)
void ApplyBoneMatrices(Actor& mi, const FrameState& state) {
    if (state.boneWorldMatrices.empty())
        return;

    const i32 bc = static_cast<i32>(state.boneWorldMatrices.size());

    // Billboarding (including inheritance through billboarded helpers) is now
    // applied inside the hierarchy traversal (MdxHierarchy::Evaluate), so these
    // bone matrices already face the camera where needed — just upload them.
    std::vector<f32> worldFlat(bc * 16);
    for (i32 i = 0; i < bc; i++)
        std::memcpy(&worldFlat[i * 16], &state.boneWorldMatrices[i].data[0][0], 64);
    mi.render.skinning.UpdateNodeMatrices(bc, worldFlat.data());
    mi.render.skinning.SetPaletteOverride(state.paletteOverride);
}

void ApplyRibbonFrameStates(Actor& mi, const FrameState& state, ribbon::RibbonService& ribbons,
                            const ribbon::GroundQuery& queryGround) {
    for (const auto& rs : state.ribbonStates)
        ribbons.SetState(mi.handle, rs.emitterId, ribbon::ToRibbonState(rs, queryGround));
}

void ApplyParticleFrameStates(Actor& mi, const FrameState& state,
                              particle::ParticleService& particles, const Vector3f& camPos,
                              const Matrix44f& view, i32 frameDtMs, SceneManager* scene) {
    // WoW fades an emitter's rate with distance, measured once per MODEL from
    // its world transform — not per emitter from the bone the emitter rides.
    // Every dialect but WoW's ignores the value entirely.
    //
    // In the emitter's OWN units, which for a `.m2` is yards: the falloff's
    // constants (a 50-yard knee, a 0.25 floor) are calibrated against gameplay
    // distances, and the transform above has already scaled the model into
    // renderer units by WorldScale — 100 for WoW. Feeding it the unscaled
    // number puts every emitter past the knee and pins the whole scene at the
    // floor, which looks like a working falloff and is a quarter-rate bug.
    const Vector3f origin = whiteout::transform_point({0, 0, 0}, mi.ScaledWorldTransform());
    const f32 dx = origin.x - camPos.x, dy = origin.y - camPos.y, dz = origin.z - camPos.z;
    const f32 distSq = dx * dx + dy * dy + dz * dz;
    const f32 scale = (mi.worldScale > 0.0f) ? mi.worldScale : 1.0f;
    const f32 viewDist = (distSq > 0.0f) ? (std::sqrt(distSq) / scale) : 0.0f;

    // One source, and one table, for every bone generator on the model.
    std::vector<FrameState::BoneSpawn> boneTable;
    const Actor* boneSource = nullptr;
    bool boneResolved = false;

    for (usize i = 0; i < state.particleStates.size(); ++i) {
        const auto& ps = state.particleStates[i];
        // A model-particle emitter is registered under ChildModel, but its
        // animated state is an ordinary ParticleFrameState — the sim does not
        // care what the output is, so this loop drives both id spaces.
        auto* registered = particles.GetEmitter(
            mi.handle,
            ps.modelParticle ? particle::ParticleOutput::ChildModel
                             : particle::ParticleOutput::Billboard,
            ps.emitterId);
        auto* em = registered ? registered->AsEmitter2() : nullptr;
        if (!em)
            continue;

        // Everything the emitter itself needs — rate, spawn params, gravity,
        // visibility, transform — goes through one virtual call, so this loop
        // no longer has to know which kind of emitter it is driving.
        em->ApplyState(ps);
        em->SetViewDistance(viewDist);
        // A bone generator spawns off its source's skeleton, which only this
        // layer can find.
        if (ps.boneGenerator) {
            if (!boneResolved && scene) {
                boneSource = ResolveBoneEmitterSource(
                    mi, ps.boneSourceRelinks,
                    [scene](u32 h) -> const Actor* { return scene->Actors().Find(h); },
                    boneTable);
            }
            boneResolved = true;
            em->SetBoneSource(boneTable,
                              boneSource ? &boneSource->ScaledWorldTransform() : nullptr);
        }

        if (em->IsSc2()) {
            // What a model particle's pose reads from the scene, and the
            // actor's world scale it runs its SC2 units against.
            em->SetSceneSc2(view, mi.worldScale);
            // Shape 7 is born on the live surface. Node matrices, not the
            // palette's offsets, for the reason the Diablo III push gives:
            // these were written by ApplyBoneMatrices at the top of this pass.
            if (em->Desc().sc2.emit.shape == static_cast<u8>(particle::sc2::SpawnShape::Mesh)) {
                const auto data = mi.render.skinning.SharedData();
                em->SetEmitMeshPose(mi.render.skinning.NodeMatrices(),
                                    data ? std::span<const Matrix44f>(data->inverseBindMatrices)
                                         : std::span<const Matrix44f>{},
                                    mi.ScaledWorldTransform());
            }
        }

        // StarCraft II's squirt keys: a burst when a playhead steps over a
        // key, which takes last frame's cursors — actor memory, like the WC3
        // squirt edge below. Every player the model is playing, not the top
        // layer alone.
        if (em->IsSc2() && i < mi.render.sc2ParticleClocks.size()) {
            const particle::sc2::Crossing crossing = particle::sc2::CrossSquirtKeys(
                em->Desc().sc2, state.sc2AnimPlayers, mi.render.sc2ParticleClocks[i], frameDtMs);
            for (usize s = 0; s < crossing.bursts.size(); ++s) {
                if (crossing.bursts[s] != 0)
                    em->QueueBurst(static_cast<u32>(s), crossing.bursts[s]);
            }
            // The pre-roll follows the ACTIVE sequence, which the player list
            // does not name: a global loop starting under it asks nothing.
            em->SetActiveSequenceSc2(particle::sc2::ActiveSequence(state.sc2AnimPlayers));
            // `Tick`'s time accessor: the first live player's speed, or 0.
            em->SetPlayerSpeedSc2(state.sc2AnimPlayers.empty() ? 0.0f : mi.playbackSpeed);
        }

        // The squirt edge (rate crossing zero) is actor state, not emitter
        // state: it needs last frame's rate, which lives on the actor.
        if (ps.squirting) {
            auto& st = mi.render.pe2State[i];
            if (st.emissionValid) {
                if (ps.emissionRate > 0.02f && st.lastEmissionRate <= 0.02f)
                    em->SetSquirtPending(true);
            }
            st.lastEmissionRate = ps.emissionRate;
            st.emissionValid = true;
        }
    }
}

// StarCraft II force fields push every SC2 emitter in the scene, so a model's
// go to the service whether it emits anything or not — in SC2 units, as the
// emitters' own runtimes run: the profile's scale off, the actor's own kept.
void ApplySc2ForceFields(Actor& mi, const FrameState& state,
                         particle::ParticleService& particles) {
    if (state.sc2Forces.empty())
        return;
    std::vector<renderer::sc2::ForceFieldInstance> fields(state.sc2Forces.size());
    auto& hold = mi.render.sc2ForceHold;
    if (hold.size() != fields.size())
        hold.assign(fields.size(), {0.0f, 1.0f, 1.0f, 1.0f});
    for (usize i = 0; i < fields.size(); ++i) {
        const FrameState::Sc2ForceField& s = state.sc2Forces[i];
        renderer::sc2::ForceFieldInstance& f = fields[i];
        f.type = s.type;
        f.shape = s.shape;
        f.flags = s.flags;
        f.channels = s.channels;
        if (s.live)
            hold[i] = {s.strength, s.width, s.height, s.length};
        f.strength = hold[i][0];
        f.width = hold[i][1];
        f.height = hold[i][2];
        f.length = hold[i][3];
        f.world = particle::sc2::Mat16(particle::sc2::FromHostSpace(s.transform, mi.worldScale));
    }
    particles.SetForceFieldsSc2(mi.handle, fields);
}

// A model's own projectors: each spawns, holds and fades its splats on the
// real clock, so a paused model still finishes a fade (SC2_PROJECTOR_FIX_PLAN
// D1); the survivors are what the renderer draws.
void ApplySc2Projectors(Actor& mi, const FrameState& state, i32 frameDtMs, u32 seed) {
    auto& lives = mi.render.sc2ProjectorLife;
    std::vector<const FrameState::ProjectorState*> at(lives.size(), nullptr);
    for (const auto& p : state.projectors) {
        if (p.projector < 0)
            continue;
        if (static_cast<usize>(p.projector) >= at.size()) {
            at.resize(static_cast<usize>(p.projector) + 1, nullptr);
            lives.resize(at.size());
        }
        at[static_cast<usize>(p.projector)] = &p;
    }
    mi.render.activeProjectors.clear();
    const Matrix44f world = mi.ScaledWorldTransform();
    const f32 dt = static_cast<f32>(std::max(frameDtMs, 0)) * 0.001f;
    for (usize i = 0; i < lives.size(); ++i)
        renderer::sc2::StepSc2ProjectorLife(lives[i], at[i], dt, world, seed * 31u + static_cast<u32>(i),
                                            mi.render.activeProjectors);
}

// PE1 emitters live in the same service; only the frame-state struct differs.
void ApplyChildModelFrameStates(Actor& mi, const FrameState& state,
                                particle::ParticleService& particles) {
    for (const auto& ps : state.pe1States) {
        auto* em = particles.GetEmitter(mi.handle, particle::ParticleOutput::ChildModel,
                                        ps.emitterId);
        // Asked, not a static_cast: the child-model space is no longer PE1's
        // alone — a `.prt` whose particles are models registers there too, and
        // it has no PE1 state to apply. One actor cannot produce both, so this
        // never fires; it costs a virtual call per PE1 emitter per frame and
        // buys a reinterpret that would be silent.
        auto* e2 = em ? em->AsEmitter2() : nullptr;
        auto* pe1 = e2 ? e2->AsChildModel() : nullptr;
        if (!pe1)
            continue;
        pe1->ApplyPE1State(ps);
    }
}

void ApplyCornFrameStates(Actor& mi, const FrameState& state, const ActorEvalContext& ctx) {
    if (!ctx.cornEffects)
        return;

    // Resolve the active sequence name once per actor so each emitter can
    // re-evaluate its `animVisibilityGuide` against it. Mirrors the engine's
    // CParticleEmitter (corn fx)::SetCurrentAnimationName call site.
    // `Sequences()` returns by VALUE — keep the std::string alive across
    // the loop or the .c_str() pointers go invalid.
    std::string curAnimName;
    bool forcedLoopNonLooping = false;
    {
        const i32 sidx = mi.animation.ActiveSequenceIndex();
        const auto seqs = mi.animation.Sequences();
        if (sidx >= 0 && sidx < (i32)seqs.size()) {
            curAnimName = seqs[sidx].name;
            forcedLoopNonLooping = mi.ignoreNonLooping && seqs[sidx].nonLooping;
        }
    }

    // Per-actor team color — Actor::teamColor is packed 0x00BBGGRR with
    // alpha implicit 0xFF (matches Actor::SetTeamColor's encoding). Each
    // corn fx emitter owns the color it pushes to cornflakes via the
    // Game.TeamColor attribute, so every actor's emitters get THIS
    // actor's swatch even when two actors of the same MDX coexist.
    const Vector4f teamRGBA = {
        ((mi.teamColor) & 0xFF) / 255.0f,
        ((mi.teamColor >> 8) & 0xFF) / 255.0f,
        ((mi.teamColor >> 16) & 0xFF) / 255.0f,
        1.0f,
    };

    // Effective owning-agent visibility: the actor's own parentVisibility
    // (carries the attachment-slot signal) AND the visibility of every
    // ancestor up to the root (PE1 / SPN / Attachment children inherit the
    // hide signal of the unit they belong to, even when the immediate
    // parentVisibility field on the child has never been written by an
    // attachment driver). cs.visibility carries the per-emitter bone-chain
    // gate computed by gateByBoneAncestors in the MDX evaluator.
    bool ancestorVisible = mi.parentVisibility > 0.0f;
    if (ctx.scene) {
        for (u32 ph = mi.parent; ph != 0 && ancestorVisible;) {
            auto* p = ctx.scene->Actors().Find(ph);
            if (!p)
                break;
            if (p->parentVisibility <= 0.0f) {
                ancestorVisible = false;
                break;
            }
            ph = p->parent;
        }
    }

    for (const auto& cs : state.cornStates) {
        auto* em = ctx.cornEffects->GetEmitter(mi.handle, cs.emitterId);
        if (!em)
            continue;
        em->SetCurrentAnimationName(curAnimName.c_str());
        // Every frame, so the emitter's last-seen cycle never goes stale; it
        // re-arms only on a forced loop's wrap.
        em->SyncSequenceCycle(mi.animation.Playlist().SequenceCycle(), forcedLoopNonLooping);
        em->SetReplaceableColor(teamRGBA);
        em->SetTrigger(cs.trigger);
        em->SetModelToWorld(cs.transform);
        em->SetScale(cs.scale);
        em->SetEmissionRateMultiplier(cs.emissionRateMul);
        em->SetLifeSpanMultiplier(cs.lifeSpanMul);
        em->SetSpeedMultiplier(cs.speedMul);
        em->SetColor(cs.color);
        for (const auto& [name, value] : cs.attributes)
            em->SetHostAttribute(name, {value.x, value.y, value.z, value.w});
        const bool nodeVisible = cs.visibility > 0.0f;
        em->SetOwningAgentVisibility(ancestorVisible && nodeVisible);
    }
}

// The active sequence's [start, end] in milliseconds, or the whole timeline
// when there is no sequence to ask. Both event pools window on it.
void SequenceWindowMs(const Actor& mi, i32 activeSeq, i32& lo, i32& hi) {
    lo = 0;
    hi = 0x7FFFFFFF;
    if (!mi.animation.Source())
        return;
    auto seqs = mi.animation.Source()->GetSequences();
    if (activeSeq >= 0 && activeSeq < (i32)seqs.size()) {
        lo = seqs[activeSeq].startMs;
        hi = seqs[activeSeq].endMs;
    }
}

void ApplyAttachmentStates(Actor& mi, const FrameState& state, const ActorEvalContext& ctx) {
    if (!ctx.scene)
        return;
    const i32 ancestorClock = AncestorActorTimeMs(mi, ctx.scene->Actors());
    // The place arrives in the parent's rendered space, which carries the
    // profile's world scale; the child applies its own on top.
    const auto put = [&](Actor& child, const Matrix44f& place, bool visible, bool mirrored) {
        const f32 unscale = 1.0f / child.worldScale;
        child.worldTransform =
            child.worldScale == 1.0f ? place : Matrix44f::scaling({unscale, unscale, unscale}) * place;
        child.parentVisibility = visible ? 1.0f : 0.0f;
        // SetReverseCulling recurses into the child list, so an attachment
        // inherits its parent's winding rather than keeping its own.
        child.mirrored = mi.mirrored != mirrored;
    };
    for (const Actor::HungModel& hung : mi.hungModels) {
        auto* child = ctx.scene->Actors().Find(hung.handle);
        const auto at = std::find_if(state.attachmentStates.begin(), state.attachmentStates.end(),
                                     [&](const auto& as) { return as.attachmentIndex == hung.slot; });
        const bool atOrigin = hung.slot < 0;
        if (child && (atOrigin || at != state.attachmentStates.end()))
            put(*child, hung.pose * (atOrigin ? mi.ScaledWorldTransform() : at->transform),
                atOrigin || at->visibility > 0.0f, hung.mirrored);
    }
    for (auto& as : state.attachmentStates) {
        if (as.attachmentIndex < 0 || as.attachmentIndex >= (i32)mi.attachmentSlots.size())
            continue;
        auto& slot = mi.attachmentSlots[as.attachmentIndex];
        if (slot.childModelHandle == 0)
            continue;
        auto* child = ctx.scene->Actors().Find(slot.childModelHandle);
        if (!child)
            continue;

        const bool visible = (as.visibility > 0.0f);
        put(*child, as.transform, visible, false);

        if (visible && !slot.wasVisible) {
            child->animation.SetBirthTimeMs(ancestorClock);
            auto seqs = child->animation.Sequences();
            if (!seqs.empty()) {
                // Was libc `rand()` — never seeded, state shared process-wide,
                // so the sequence a re-shown attachment picks depended on how
                // many other draws had consumed the global stream. MixSeed is
                // the particle sim's deterministic mixer; keying it on the
                // parent handle and the slot makes the choice a function of
                // the scene.
                const u32 pick = particle::MixSeed(mi.handle, (u32)as.attachmentIndex);
                child->animation.SetActiveSequenceIndex((i32)(pick % (u32)seqs.size()));
            }
            slot.wasVisible = true;
        } else if (!visible) {
            slot.wasVisible = false;
        }
    }
}

#if WDX_ENABLE_D3 || WDX_ENABLE_D4
// The rotation part of a bone matrix, orthonormalised. A scaled bone would
// otherwise hand the birth quaternion a scale, and a quaternion has nowhere
// to put one.
Quaternion RotationOf(const Matrix44f& m) {
    Vector3f x{m.data[0][0], m.data[0][1], m.data[0][2]};
    Vector3f y{m.data[1][0], m.data[1][1], m.data[1][2]};
    Vector3f z{m.data[2][0], m.data[2][1], m.data[2][2]};
    x.normalize();
    y.normalize();
    z.normalize();
    const f32 tr = x.x + y.y + z.z;
    Quaternion q = Quaternion::identity();
    if (tr > 0.0f) {
        const f32 s = std::sqrt(tr + 1.0f) * 2.0f;
        q = {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, 0.25f * s};
    } else if (x.x > y.y && x.x > z.z) {
        const f32 s = std::sqrt(1.0f + x.x - y.y - z.z) * 2.0f;
        q = {0.25f * s, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
    } else if (y.y > z.z) {
        const f32 s = std::sqrt(1.0f + y.y - x.x - z.z) * 2.0f;
        q = {(y.x + x.y) / s, 0.25f * s, (z.y + y.z) / s, (z.x - x.z) / s};
    } else {
        const f32 s = std::sqrt(1.0f + z.z - x.x - y.y) * 2.0f;
        q = {(z.x + x.z) / s, (z.y + y.z) / s, 0.25f * s, (x.y - y.x) / s};
    }
    q.normalize();
    return q;
}
#endif

#if WDX_ENABLE_D3
// Diablo III emitters take no FrameState at all. Everything animated about a
// `.prt` lives inside the file, evaluated against the system's own clock, so
// the one thing the host owes an emitter is where it is — its bone's world
// matrix, decomposed into a position and an orientation. That orientation is
// load-bearing: it is frozen onto every particle at birth and is what makes
// the emitter-local kinematic triple local.
void ApplyD3ParticleFrames(Actor& mi, const FrameState& state,
                           particle::ParticleService& particles,
                           const ActorEvalContext& ctx) {
    particles.ForModelEmitters(mi.handle, [&](const particle::EmitterKey&,
                                              particle::ParticleEmitter& e) {
        auto* d3 = e.AsD3();
        if (!d3)
            return;
        d3->SetView(ctx.viewProj, ctx.camTarget);
        // A detached system (trigger type 25) keeps where it fired.
        Matrix44f m = d3->ModelToWorld();
        if (d3->CameraRelative()) {
            // Bit 18 (`TickEmitter` S:0x71000AEDF0): camera + flCameraDistScale
            // x the eye's distance from its focus, along the view, every tick;
            // the attach transform is ignored and the rotation is the spawn's.
            const Vector3f fwd{-ctx.view.data[0][2], -ctx.view.data[1][2], -ctx.view.data[2][2]};
            const Vector3f off{ctx.camTarget.x - ctx.camPos.x, ctx.camTarget.y - ctx.camPos.y,
                               ctx.camTarget.z - ctx.camPos.z};
            const f32 s = d3->D3Desc().cameraDistScale *
                          std::sqrt(off.x * off.x + off.y * off.y + off.z * off.z);
            const Vector3f p{ctx.camPos.x + fwd.x * s, ctx.camPos.y + fwd.y * s,
                             ctx.camPos.z + fwd.z * s};
            m.data[3][0] = p.x;
            m.data[3][1] = p.y;
            m.data[3][2] = p.z;
            d3->SetModelToWorld(m);
            d3->SetWorldPosition(p);
        } else if (!d3->HoldsPlacement()) {
            const i32 bone = d3->AttachBone();
            m = mi.ScaledWorldTransform();
            if (bone >= 0 && bone < static_cast<i32>(state.boneWorldMatrices.size()))
                m = state.boneWorldMatrices[bone] * m;
            // The hardpoint's own frame, inside the bone. Identity unless the
            // event named a hardpoint, so a bone-attached or origin-attached
            // emitter costs nothing here.
            m = d3->AttachOffset() * m;
            d3->SetModelToWorld(m);
            d3->SetWorldPosition(whiteout::transform_point({0, 0, 0}, m));
            d3->NotePlaced();
        }
        d3->SetVisible(true);
        // Renderer units per Diablo III unit. The matrix above already carries
        // it, so the emitter's POSITION arrives scaled while every size, extent
        // and speed inside the `.prt` is still raw — and the two are added
        // together. Without this a particle draws at 1/17th of its authored
        // size and its whole flight path shrinks to a clump on the bone.
        d3->SetUnitScale(mi.worldScale);
        // Render modes 9 and 10 conform their quads to the ground, through the
        // query the scene's particle service installs on every emitter it holds
        // — once, and again only when the host replaces it — so it is not
        // copied into the emitter here every frame.
        // Render modes 0 and 13 turn a spawned CHILD ACTOR to the camera, and
        // that decision is made at emit rather than at draw, so the emitter has
        // to be holding the view direction before it emits.
        d3->SetCameraForward(
            {-ctx.view.data[0][2], -ctx.view.data[1][2], -ctx.view.data[2][2]});
        // The live surface, for the three mesh emitter shapes. Node matrices
        // rather than the palette's offset matrices: those are recomputed on
        // the draw path and would be a frame stale here, while these were
        // written by ApplyBoneMatrices at the top of this same pass.
        if (d3->HasEmitMesh()) {
            const auto data = mi.render.skinning.SharedData();
            d3->SetEmitMeshPose(mi.render.skinning.NodeMatrices(),
                                data ? std::span<const Matrix44f>(data->inverseBindMatrices)
                                     : std::span<const Matrix44f>{},
                                mi.ScaledWorldTransform());
        }
        d3->SetEmitterOrientation(RotationOf(m));
    });
}

#endif

#if WDX_ENABLE_D4
// A Diablo IV system rides the actor's origin: where it is and how it turns,
// each frame. Everything else it evaluates against its own clock.
void ApplyD4ParticleFrames(Actor& mi, const FrameState& state, particle::ParticleService& particles,
                           const ActorEvalContext& ctx) {
    const Matrix44f& view = ctx.view;
    const Matrix44f world = mi.ScaledWorldTransform();
    // Renderer units per game metre; the system runs in metres and its quads
    // are scaled out as they are built.
    const f32 units = std::sqrt(world.data[0][0] * world.data[0][0] + world.data[0][1] * world.data[0][1] +
                                world.data[0][2] * world.data[0][2]);
    // A node's world under the actor's, then a frame inside it.
    const auto onNode = [&](i32 node, const Matrix44f& offset) {
        Matrix44f m = world;
        if (node >= 0 && node < static_cast<i32>(state.boneWorldMatrices.size()))
            m = state.boneWorldMatrices[static_cast<usize>(node)] * m;
        return offset * m;
    };
    particles.ForModelEmitters(mi.handle, [&](const particle::EmitterKey&, particle::ParticleEmitter& e) {
        // A trail takes each link's transform in metres; it sorts on link 0.
        if (auto* trail = dynamic_cast<particle::d4::Trail*>(&e)) {
            std::vector<particle::d4::Trail::Pose> poses;
            Matrix44f first = world;
            for (const auto& link : trail->Links()) {
                const Matrix44f m = onNode(link.node, link.offset);
                if (poses.empty())
                    first = m;
                const Quaternion q = RotationOf(m);
                const Vector3f o = whiteout::transform_point({0, 0, 0}, m);
                poses.push_back({{q.x, q.y, q.z, q.w}, {o.x / units, o.y / units, o.z / units}});
            }
            trail->SetModelToWorld(first);
            trail->SetUnitScale(units);
            trail->SetPoses(poses);
            trail->SetVisible(true);
            return;
        }
        // A rope the same way; it ignores the pose of a link it lays out.
        if (auto* rope = dynamic_cast<particle::d4::Rope*>(&e)) {
            std::vector<particle::d4::Rope::Pose> poses;
            Matrix44f first = world;
            for (const auto& link : rope->Links()) {
                const Matrix44f m = onNode(link.node, link.offset);
                if (poses.empty())
                    first = m;
                const Quaternion q = RotationOf(m);
                const Vector3f o = whiteout::transform_point({0, 0, 0}, m);
                poses.push_back({{q.x, q.y, q.z, q.w}, {o.x / units, o.y / units, o.z / units}});
            }
            rope->SetModelToWorld(first);
            rope->SetUnitScale(units);
            rope->SetPoses(poses);
            rope->SetVisible(true);
            return;
        }
        auto* d4 = dynamic_cast<particle::d4::Emitter*>(&e);
        if (!d4)
            return;
        // On its hardpoint (`Attach_WorldTransform`): frame A on its node,
        // the turn its trigger asks for, then frame B after that turn, in
        // metres. A detached one keeps where it was first put; `dwFlags`
        // 0x40000 stands before the camera, keeping its first turn.
        if (!d4->Holds()) {
            const auto& a = d4->GetAttach();
            const Matrix44f at = onNode(a.node, a.offset);
            const Quaternion aq = RotationOf(at), wq = RotationOf(world), lq = RotationOf(a.local);
            Vector3f origin;
            particle::d4::Quat q;
            particle::d4::PlaceFrameB(whiteout::transform_point({0, 0, 0}, at), {aq.x, aq.y, aq.z, aq.w},
                                      {wq.x, wq.y, wq.z, wq.w}, a.turn,
                                      {a.local.data[3][0], a.local.data[3][1], a.local.data[3][2]},
                                      {lq.x, lq.y, lq.z, lq.w}, units, origin, q);
            const particle::d4::EmitterDesc& d = d4->Desc();
            if ((d.flags & 0x40000u) && units > 0.0f) {
                const f32 r = d.distanceFromCamera * units;
                origin = {ctx.camPos.x - view.data[0][2] * r, ctx.camPos.y - view.data[1][2] * r,
                          ctx.camPos.z - view.data[2][2] * r};
                if (d4->Placed())
                    q = d4->Orientation();
            }
            d4->SetModelToWorld(
                animation::ComposePivotSRT(origin, {q.x, q.y, q.z, q.w}, {units, units, units}, {0, 0, 0}));
            d4->SetWorldPosition(origin);
            d4->SetUnitScale(units);
            if (units > 0.0f)
                d4->SetPlacement({origin.x / units, origin.y / units, origin.z / units}, q);
        }
        d4->SetVisible(true);
        const f32 toMetres = units > 0.0f ? 1.0f / units : 0.0f;
        // Where its attractor stands, detached or not.
        if (const auto& to = d4->GetAttach().target; to.linked) {
            const Matrix44f m = onNode(to.node, to.offset);
            const Quaternion q = RotationOf(m);
            const Vector3f o = whiteout::transform_point({0, 0, 0}, m);
            d4->SetTargetPlacement({o.x * toMetres, o.y * toMetres, o.z * toMetres}, {q.x, q.y, q.z, q.w});
        }
        // The surface it is born on, as this frame poses it, in metres.
        if (d4->HasEmitMesh()) {
            const auto data = mi.render.skinning.SharedData();
            Matrix44f metres = world;
            for (auto& row : metres.data)
                for (int c = 0; c < 3; ++c)
                    row[c] *= toMetres;
            d4->SetEmitMeshPose(mi.render.skinning.NodeMatrices(),
                                data ? std::span<const Matrix44f>(data->inverseBindMatrices)
                                     : std::span<const Matrix44f>{},
                                metres);
        }
        d4->SetCamera({view.data[0][0], view.data[1][0], view.data[2][0]},
                      {view.data[0][1], view.data[1][1], view.data[2][1]},
                      {-view.data[0][2], -view.data[1][2], -view.data[2][2]},
                      {ctx.camPos.x * toMetres, ctx.camPos.y * toMetres, ctx.camPos.z * toMetres});
    });
}
#endif

// A child that rides its parent at a placement stamped at spawn: a Diablo III
// hardpoint model a TriggerEvent named, or a WMO doodad. There is no
// attachment node and no per-frame track behind either, so this is the whole
// of the per-frame work; the arithmetic is in BoneRidingTransform.
void ApplyRidingChildren(Actor& mi, const FrameState& state, const ActorEvalContext& ctx) {
    if (!ctx.scene || mi.children.empty())
        return;
    for (u32 h : mi.children) {
        auto* child = ctx.scene->Actors().Find(h);
        if (!child || !child->ridesParentBone)
            continue;
        child->worldTransform = BoneRidingTransform(mi, state.boneWorldMatrices, *child);
        child->parentVisibility = mi.parentVisibility;
        child->mirrored = mi.mirrored;
    }
}

} // namespace

Matrix44f BoneRidingTransform(const Actor& parent, std::span<const Matrix44f> parentBones,
                              const Actor& child) {
    // `S * W == X * S * parentWorld`, so `W = S^-1 * X * parentScaled`. S is a
    // uniform scale times a basis swap, so its inverse is one matrix.
    Matrix44f x = child.attachParentOffset;
    const i32 bone = child.attachParentBone;
    if (bone >= 0 && bone < static_cast<i32>(parentBones.size()))
        x = x * parentBones[static_cast<usize>(bone)];

    const f32 inv = (child.worldScale > 0.0f) ? 1.0f / child.worldScale : 1.0f;
    Matrix44f invS = Matrix44f::scaling({inv, inv, inv});
    if (child.sourceSpace != kDefaultCoordSpace)
        invS = invS * CoordinateSystem::BasisChange(kDefaultCoordSpace, child.sourceSpace);
    return invS * (x * parent.ScaledWorldTransform());
}

const Actor* ResolveBoneEmitterSource(const Actor& actor, bool relinks,
                                      const std::function<const Actor*(u32)>& find,
                                      std::vector<FrameState::BoneSpawn>& table) {
    table.clear();
    for (u32 h = actor.parent; h != 0;) {
        const Actor* a = find(h);
        if (!a)
            break;
        const auto& source = a->animation.Source();
        if (source && source->BoneSpawnTable(a->render.skinning.NodeMatrices(),
                                             a->ScaledWorldTransform(), table)) {
            const f32 inv = (a->worldScale > 0.0f) ? 1.0f / a->worldScale : 1.0f;
            for (FrameState::BoneSpawn& e : table) {
                e.pos = {e.pos.x * inv, e.pos.y * inv, e.pos.z * inv};
                e.parentPos = {e.parentPos.x * inv, e.parentPos.y * inv, e.parentPos.z * inv};
            }
            return a;
        }
        if (!relinks)
            break;
        h = a->parent;
    }
    table.clear();
    return nullptr;
}

void Actor::ApplyFrameState(const FrameState& state, i32 localTimeMs, const ActorEvalContext& ctx) {
    ApplyBoneMatrices(*this, state);
    render.ApplyGeosetStates(state);
    if (!geosetTintOverrides.empty())
        render.ApplyGeosetTintOverrides(geosetTintOverrides);
    if (!geosetColorScales.empty())
        render.ApplyGeosetColorScales(geosetColorScales);
    render.ApplyLayerStates(state);
    render.ApplyLayerUvOverrides(layerUvOverrides);
    if (!state.projectors.empty() || !render.sc2ProjectorLife.empty())
        ApplySc2Projectors(*this, state, ctx.frameDtMs,
                           ctx.scene ? ActorInstanceSeed(*this, ctx.scene->Actors()) : handle);
    if (ctx.particles) {
        ApplySc2ForceFields(*this, state, *ctx.particles);
        ApplyParticleFrameStates(*this, state, *ctx.particles, ctx.camPos, ctx.view,
                                 ctx.frameDtMs, ctx.scene);
    }
    if (ctx.ribbons)
        ApplyRibbonFrameStates(*this, state, *ctx.ribbons, ctx.queryGround);
    if (ctx.particles)
        ApplyChildModelFrameStates(*this, state, *ctx.particles);
#if WDX_ENABLE_D3
    // Before ApplyD3ParticleFrames on purpose: an attachment firing this frame
    // registers its emitter here, and the call below is what puts it on its
    // hardpoint instead of leaving it a frame at the origin.
    if (ctx.fireEvents && !d3Attachments.Empty()) {
        i32 lo = 0, hi = 0x7FFFFFFF;
        SequenceWindowMs(*this, animation.ActiveSequenceIndex(), lo, hi);
        const auto& sc = state.sourceCursor;
        d3Attachments.Tick(*this, animation.ActiveSequenceIndex(), localTimeMs, lo, hi,
                           {sc.variant, sc.lap, sc.localMs, sc.lengthMs}, ctx.particles);
    }
    if (ctx.particles)
        ApplyD3ParticleFrames(*this, state, *ctx.particles, ctx);
#endif
#if WDX_ENABLE_D4
    // Before the emitters are placed: what starts this frame is placed with them.
    if (ctx.particles && d4Effects)
        d4Effects->Tick(*this, animation.ActiveSequenceIndex(), localTimeMs, ctx.sceneAnimationTimeMs,
                        ctx.fireEvents, *ctx.particles);
    if (ctx.particles)
        ApplyD4ParticleFrames(*this, state, *ctx.particles, ctx);
    if (d4Effects)
        d4Effects->Place(state.boneWorldMatrices, ScaledWorldTransform());
#endif
    ApplyRidingChildren(*this, state, ctx);

    for (i32 i = 0;
         i < (i32)state.collisionTransforms.size() && i < (i32)render.collisionShapes.size(); i++)
        render.collisionShapes[i].transform = state.collisionTransforms[i];

    // A physics body's type is per-frame, not per-file: StarCraft II keys it as
    // a channel and the physics stage resolves the inherit chains on top of
    // that, so a hero's kinematic proxies become a ragdoll's dynamic segments
    // mid-sequence. The shape list is per-template and cannot say that, which
    // is why the overlay's colour is refreshed here instead of at load. Static
    // is left alone — it is the one type that never switches.
    for (auto& cs : render.collisionShapes) {
        if (cs.bodyIndex < 0 || cs.bodyIndex >= (i32)state.physicsBodyDynamic.size())
            continue;
        const auto kind = static_cast<CollisionBodyKind>(cs.bodyKind);
        if (kind == CollisionBodyKind::None || kind == CollisionBodyKind::Static)
            continue;
        cs.bodyKind =
            static_cast<i32>(state.physicsBodyDynamic[cs.bodyIndex] ? CollisionBodyKind::Dynamic
                                                                    : CollisionBodyKind::Kinematic);
    }

    // The cloth overlay's per-frame half is a *gather*, not a transform: where
    // a particle is a palette node its live position is already sitting in the
    // matrix the shader will skin with, and where it is not the stage has left
    // it in `clothParticles`. Resolved here rather than in the debug pass so
    // that pass never has to read either.
    for (usize ci = 0; ci < render.cloths.size(); ci++) {
        auto& cloth = render.cloths[ci];
        const i32 ai = cloth.def.activeIndex;
        cloth.active =
            ai < 0 || ai >= (i32)state.clothActive.size() || state.clothActive[ai] != 0;
        // A solver that keeps its particles off the palette hands them over
        // directly instead (Diablo III); one whose particles *are* bones leaves
        // the channel empty and is gathered from the matrices below.
        if (ci < state.clothParticles.size() && !state.clothParticles[ci].empty()) {
            cloth.particles = state.clothParticles[ci];
        } else {
            cloth.particles.resize(cloth.def.particleNodes.size());
            for (usize i = 0; i < cloth.def.particleNodes.size(); i++) {
                const i32 n = cloth.def.particleNodes[i];
                cloth.particles[i] = (n >= 0 && n < (i32)state.boneWorldMatrices.size())
                                         ? Vector3f{state.boneWorldMatrices[n].data[3][0],
                                                    state.boneWorldMatrices[n].data[3][1],
                                                    state.boneWorldMatrices[n].data[3][2]}
                                         : Vector3f{0, 0, 0};
            }
        }
        cloth.colliders.resize(cloth.def.colliders.size());
        for (usize i = 0; i < cloth.def.colliders.size(); i++) {
            const auto& cd = cloth.def.colliders[i];
            cloth.colliders[i] = (cd.node >= 0 && cd.node < (i32)state.boneWorldMatrices.size())
                                     ? cd.local * state.boneWorldMatrices[cd.node]
                                     : cd.local;
        }
    }

    // Handed straight through: the spans point at solver storage the source
    // owns, and the upload that reads them runs later in this same frame.
    render.pendingDeforms = state.geosetDeforms;
    render.pendingDeforms.insert(render.pendingDeforms.end(), hostDeforms.begin(), hostDeforms.end());

    ApplyAttachmentStates(*this, state, ctx);
    ApplyCornFrameStates(*this, state, ctx);
    sc2LightFrom = state.sc2LightFrom;
    sc2LightTo = state.sc2LightTo;
    sc2LightBlend = state.sc2LightBlend;
    screenFade = state.screenFade;

    // A rest pose plays nothing, and leaving it is a jump to wherever the clock
    // is rather than a play through everything before it.
    if (restPose) {
        events.Seek();
    } else if (ctx.fireEvents && !events.Empty()) {
        const i32 activeSeq = animation.ActiveSequenceIndex();
        i32 seqStart = 0, seqEnd = 0x7FFFFFFF;
        SequenceWindowMs(*this, activeSeq, seqStart, seqEnd);
        events.Tick(*this, state.boneWorldMatrices, activeSeq, localTimeMs,
                    ctx.sceneAnimationTimeMs, seqStart, seqEnd, ctx.splats, ctx.spnSpawner,
                    ctx.sound, ctx.sc2Events);
    }
}

void Actor::Advance(f32 dtSec) {
    if (!animation.HasSource())
        return;

    // Whole milliseconds a step, the rest carried to the next: rounded alone, a
    // 1/165 s frame ran the clock 1% slow and a 1/120 s one 4% fast.
    if (dtSec > 0.0f) {
        const f32 exact = dtSec * playbackSpeed * 1000.0f + cursor.carryMs;
        const i32 dtMs = static_cast<i32>(std::floor(exact + 0.5f));
        cursor.carryMs = exact - static_cast<f32>(dtMs);
        cursor.actorTimeMs += dtMs;
    }
    animation.Advance(cursor.actorTimeMs, ignoreNonLooping);
}

void Actor::EvaluateAndApply(const ActorEvalContext& ctx) {
    if (!animation.HasSource())
        return;
    const i32 globalTime = ctx.sceneAnimationTimeMs - animation.BirthTimeMs();
    const i32 localTime = animation.TimeMs();

    // The whole stack, not just the primary play: a single-clip adapter reads
    // PrimaryClip() and is unaffected, while a layering one sees every play.
    //
    // This is the HOST-driven path only — the Max plugin's timeline scrub and
    // anything calling `ActorView::EvaluateAndApply`. Renderer-driven actors go
    // through `FrameTicker::EvaluateActorTreeRec`, which builds its own clip
    // because a child derives its cursor from an ancestor clock rather than
    // from a playlist. Any change to what a clip must carry has to land in both
    // places: fixing only this one is what left `.m3` rendering in bind pose.
    const auto clips = animation.Playlist().Clips();
    const ClipRef fallback{.sequence = animation.ActiveSequenceIndex(), .timeMs = localTime};
    PoseRequest req;
    req.clips = clips.empty() ? std::span<const ClipRef>(&fallback, 1) : clips;
    req.globalTimeMs = globalTime;
    req.forceLoop = ignoreNonLooping;
    if (ctx.scene)
        req.instanceSeed = ActorInstanceSeed(*this, ctx.scene->Actors());
    req.world = ScaledWorldTransform();
    req.cameraPos = ctx.billboardEye;
    req.view = ctx.view;
    FrameState fs = animation.Source()->Evaluate(req);
    if (facePose && render.skeleton)
        ApplyFacePose(*facePose, render.skeleton->nodeParents, render.skeleton->nodeBinds,
                      render.skeleton->nodePivots, fs.boneWorldMatrices, faceScratch);
    ApplyFrameState(fs, localTime, ctx);
}

} // namespace whiteout::flakes::renderer::model

namespace whiteout::flakes::renderer::ribbon {

RibbonState ToRibbonState(const model::FrameState::RibbonFrameState& rs, const GroundQuery& ground) {
    RibbonState st;
    st.transform = rs.transform;
    // The grid (or the host's terrain) the SC2 legacy integrator collides
    // against — the same query terrain IK plants feet on.
    st.groundQuery = ground;
    st.above = rs.above;
    st.below = rs.below;
    st.alpha = rs.alpha;
    st.color = rs.color;
    st.visibility = rs.visibility;
    st.slot = rs.slot;
    st.unitScale = rs.unitScale;
    std::copy(std::begin(rs.texAnimRow0), std::end(rs.texAnimRow0), std::begin(st.texAnimRow0));
    std::copy(std::begin(rs.texAnimRow1), std::end(rs.texAnimRow1), std::begin(st.texAnimRow1));
    // SC2 sampled block: the .m3 evaluator fills rs.sc2; MDX/M2 leave it
    // inert, so the copy is harmless for the WC3 family.
    st.sc2.speed = rs.sc2.speed;
    st.sc2.yawDeg = rs.sc2.yawDeg;
    st.sc2.pitchDeg = rs.sc2.pitchDeg;
    st.sc2.lifetime = rs.sc2.lifetime;
    st.sc2.maxLength = rs.sc2.maxLength;
    st.sc2.size3 = rs.sc2.size3;
    std::copy(std::begin(rs.sc2.color3), std::end(rs.sc2.color3), std::begin(st.sc2.color3));
    st.sc2.rotation3 = rs.sc2.rotation3;
    st.sc2.active = rs.sc2.active;
    st.sc2.splineNodeTransform = rs.sc2.splineNodeTransform;
    st.sc2.velocityBaseFactor = rs.sc2.velocityBaseFactor;
    st.sc2.velocityEndFactor = rs.sc2.velocityEndFactor;
    st.sc2.splineYawDeg = rs.sc2.splineYawDeg;
    st.sc2.splinePitchDeg = rs.sc2.splinePitchDeg;
    st.sc2.parentVelocityScale = rs.sc2.parentVelocityScale;
    st.sc2.sequence = rs.sc2.sequence;
    std::copy(std::begin(rs.sc2.waveAmp), std::end(rs.sc2.waveAmp), std::begin(st.sc2.waveAmp));
    std::copy(std::begin(rs.sc2.waveFreq), std::end(rs.sc2.waveFreq), std::begin(st.sc2.waveFreq));
    st.sc2.overlayPhase = rs.sc2.overlayPhase;
    std::copy(std::begin(rs.sc2.splineWaveAmp), std::end(rs.sc2.splineWaveAmp), std::begin(st.sc2.splineWaveAmp));
    std::copy(std::begin(rs.sc2.splineWaveFreq), std::end(rs.sc2.splineWaveFreq), std::begin(st.sc2.splineWaveFreq));
    return st;
}

} // namespace whiteout::flakes::renderer::ribbon
