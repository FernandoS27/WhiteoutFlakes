#pragma once

// CornEffectSource — a minimal IModelSource that plays a standalone corn
// effect (.pkb / .pkfx / .particles) on its own, with no model/skeleton/animation around it.
//
// MDX files carry geometry + a list of animation sequences the viewer lets you
// switch between; a .pkb is just one particle effect, so this source exposes no
// meshes and a single always-on CornFx emitter that simply runs the effect. It
// Lives in the library rather than a host: it is a file format's model
// source, not UI, and `LoaderView::SpawnEffect` hands it to bindings that
// cannot implement `IModelSource` themselves.
//
// It reuses the whole spawn pipeline: ModelLoader::SpawnUnitFromSource snapshots
// this via Build() (which routes GetCornEmitterInits into the ModelTemplate),
// stages one CornEffectsEmitter for the .pkb, and calls Evaluate() each frame —
// where we emit a single visible CornFrameState so the effect keeps playing.
//
// A one looping placeholder sequence keeps the actor ticking so Evaluate runs
// every frame; the effect's own runtime governs whether it loops or plays once.

#include "whiteout/flakes/model_source.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes::renderer::model {

class CornEffectSource : public IModelSource {
public:
    explicit CornEffectSource(std::string pkbPath) : pkbPath_(std::move(pkbPath)) {
        // Diablo II Resurrected's bakes run Y-up in the game's units and hear
        // the unit's mode; Warcraft III's are the default.
        const std::string_view p = pkbPath_;
        constexpr std::string_view kD2rExt = ".particles";
        d2r_ = p.size() > kD2rExt.size() &&
               std::equal(kD2rExt.begin(), kD2rExt.end(), p.end() - kD2rExt.size(), [](char e, char c) {
                   return e == std::tolower(static_cast<unsigned char>(c));
               });
        // Its storage spells the `data` root `data:`.
        if (d2r_ && p.starts_with("data/"))
            pkbPath_ = "data:" + pkbPath_;
    }

    // A Diablo II Resurrected `.particles` rather than a Warcraft III bake.
    bool IsD2r() const {
        return d2r_;
    }

    // No geometry, skeleton, textures, materials, or non-CornFx emitters.
    std::vector<MeshData> GetMeshes() override {
        return {};
    }
    std::vector<TextureData> GetTextures() override {
        return {};
    }
    std::vector<MaterialData> GetMaterials() override {
        return {};
    }
    SkeletonData GetSkeleton() override {
        return {};
    }
    std::vector<SkinWeightData> GetSkinWeights() override {
        return {};
    }
    std::vector<ParticleEmitterConfig> GetParticleConfigs() override {
        return {};
    }
    std::vector<effects::RibbonEmitterConfig> GetRibbonConfigs() override {
        return {};
    }
    std::vector<CollisionShapeData> GetCollisionShapes() override {
        return {};
    }

    // The whole point: one CornFx emitter bound to the .pkb. An empty
    // visibility guide means "always on", so the effect plays as soon as the
    // actor is visible and keeps running per its own runtime lifetime.
    std::vector<CornEmitterInit> GetCornEmitterInits() override {
        CornEmitterInit c;
        c.emitterId = 0;
        c.pkbPath = pkbPath_;
        c.animVisibilityGuide = ""; // always on
        // Identity multipliers: play the effect at its authored rate/life/speed
        // (per-frame CornFrameState also defaults these to 1, but seed them so
        // the very first frame before Evaluate runs emits too).
        c.defaultEmissionRate = 1.0f;
        c.defaultLifeSpan = 1.0f;
        c.defaultSpeed = 1.0f;
        c.defaultColor = {1, 1, 1, 1};
        if (d2r_) {
            // Maya's axes, (x, y, z) -> (z, x, y), as the D2R models' basis.
            c.hasSimAxes = true;
            c.simAxes = Matrix44f::identity();
            c.simAxes.data[0][0] = 0.0f;
            c.simAxes.data[0][1] = 1.0f;
            c.simAxes.data[1][1] = 0.0f;
            c.simAxes.data[1][2] = 1.0f;
            c.simAxes.data[2][2] = 0.0f;
            c.simAxes.data[2][0] = 1.0f;
            // Diablo2rProfile::kD2rUnitsToRendererUnits: the game's units, as
            // its models draw, whichever profile the effect opened under.
            c.simWorldScale = 14.4f;
            // A skill's or a death's burst plays once in the game; on its own
            // it plays again, as a loop would.
            c.replayWhenDone = true;
        }
        return {c};
    }

    // One looping placeholder sequence so the actor is "animated" and Evaluate
    // is invoked every frame (the effect, not this clock, defines playback).
    std::vector<SequenceInfo> GetSequences() const override {
        SequenceInfo s;
        s.name = "Effect";
        s.startMs = 0;
        s.endMs = 1000;
        s.nonLooping = false;
        return {s};
    }

    // A standalone corn effect has no skeleton and no tracks: the effect's own
    // runtime owns its timeline, so every field of the request but `world` is
    // irrelevant here rather than merely unimplemented.
    FrameState Evaluate(const ::whiteout::flakes::PoseRequest& req) const override {
        const Matrix44f& worldTransform = req.world;
        FrameState fs;
        FrameState::CornFrameState cs; // defaults: visible, identity, full multipliers
        cs.emitterId = 0;
        // Match the engine's MDX→corn fx spawn frame: a +π/2 Z rotation treats
        // the emitter's local +Y as spawn-forward (see mdx_model_adapter.cpp's
        // kCornFxSpawnFrameRotation). Invisible for radially-symmetric glows,
        // but keeps directional effects (beams, cones) oriented as in-game.
        // A D2R effect sits in its frame as authored, its unit standing still
        // (`MonsterState` 1, neutral, an int).
        cs.transform = d2r_ ? worldTransform : Matrix44f::rotation_z(1.5707963267948966f) * worldTransform;
        if (d2r_) {
            constexpr i32 kNeutral = 1;
            Vector4f mode{0, 0, 0, 0};
            std::memcpy(&mode.x, &kNeutral, sizeof(kNeutral));
            // A missile reads its flight from the game (`MissileFrames`, and
            // `MissileCurrentFrame` at its 25 frames a second); on its own it
            // flies 2 s, again and again. An effect without them ignores them.
            constexpr f32 kMissileFrames = 50.0f;
            const f32 elapsed = req.clips.empty() ? 0.0f : static_cast<f32>(req.clips.front().elapsedMs);
            const f32 frame = std::fmod(std::max(elapsed, 0.0f) / 40.0f, kMissileFrames);
            cs.attributes = {{"MonsterState", mode},
                             {"MissileFrames", {kMissileFrames, 0, 0, 0}},
                             {"MissileCurrentFrame", {frame, 0, 0, 0}}};
        }
        fs.cornStates.push_back(cs);
        return fs;
    }

private:
    std::string pkbPath_;
    bool d2r_ = false;
};

} // namespace whiteout::flakes::renderer::model
