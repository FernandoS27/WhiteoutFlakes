#pragma once

// Shared camera-framing helpers used by the model viewer and the model
// explorer: position an orbital camera to fit a freshly-loaded model or a
// standalone PopcornFX effect. Factored here so both tools frame identically.

#include "renderer/types.h" // u32
#include "whiteout/flakes/display.h" // CameraPreset
#include "whiteout/flakes/model_source.h" // ModelBounds, FrameState

#include <optional>
#include <vector>

namespace whiteout::mdx {
struct Model;
}

namespace whiteout::flakes::renderer {
class Camera;
class RenderService;
namespace model {
struct Actor;
}
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes::tools {

// Index of the actor's "stand" sequence (first whose name contains "stand",
// case-insensitive). Falls back to 0 (the first sequence) when there is no
// stand, or -1 when the actor has no sequences at all.
int PickStandSequenceIndex(renderer::model::Actor* hero);

// True when the model has any Reforged HD material layer (a non-SD shader) —
// such models must render in RenderMode::HD; classic SD geometry mangles in the
// HD pipeline and vice-versa, so each thumbnail picks its mode from this.
bool IsHdModel(renderer::model::Actor* hero);

// The same of a parsed model. A PopcornFX emitter counts as an HD layer does:
// the classic game has none, so a model of emitters alone is Reforged's, and
// reads its effects under its own overlay.
bool IsHdModel(const whiteout::mdx::Model& model);

// The model's own cameras (its template's, else its source's), placed as the
// actor is drawn: through its world scale and basis, which leaves a Warcraft
// III camera exactly as authored.
std::vector<CameraPreset> ModelCameraPresets(const renderer::model::Actor* hero);

// The lens of a camera the drawn frame poses (FrameState::cameras) onto `cam`:
// its field of view, clip planes and depth of field.
void ApplyPosedLens(renderer::Camera& cam, const FrameState::CameraPose& pose);

// Applies the model's first camera (its portrait / cinematic camera) to `cam`
// as a fixed pose. Returns false when the model has none, so the caller can
// fall back to auto-framing.
bool ApplyModelCamera(renderer::Camera& cam, renderer::model::Actor* hero);

// How tightly a frame holds the model: from the camera's own direction, or
// loose enough to keep it whole from every yaw, for a turntable.
enum class FrameFit { View, Turntable };

struct FrameOptions {
    FrameFit fit = FrameFit::View;
    // Keep the camera's yaw and pitch instead of the three-quarter view.
    bool keepView = false;
    // The sequence whose box is framed; the playing one when unset.
    std::optional<i32> sequence;
};

// Frames `cam` (set to orbital) on the box the model covers while a sequence
// plays (IModelSource::GetFramingBounds), placed as the actor is drawn, fitted
// to a view of `aspect`, and with the orbit's reach, closest approach and clip
// planes sized to the model.
void FrameCameraToModel(renderer::Camera& cam, renderer::model::Actor* hero, f32 aspect,
                        const FrameOptions& options = {});

// The box to frame, in world units: the source's for @p sequence, else the
// bounds stamped at spawn, through the transform the actor is drawn with.
// Invalid when the actor has none.
ModelBounds WorldFramingBox(renderer::model::Actor* hero, i32 sequence);

// How far from the box's centre a view along @p forward, with @p right and
// @p up its screen axes, must stand for every corner to fall inside half-angle
// tangents @p tanH and @p tanV.
f32 FitDistance(const Vector3f& lo, const Vector3f& hi, const Vector3f& forward, const Vector3f& right,
                const Vector3f& up, f32 tanH, f32 tanV);

// The clip planes for the orbit where it is now: the far plane well past the
// framed model, the near plane at the share of it the defaults (1, 10000)
// have, which is what a 24-bit depth buffer resolves.
void FitOrbitClip(renderer::Camera& cam);

// Frames `cam` on a standalone effect's LIVE particle cloud, queried from the
// renderer. Returns false until the effect has spawned particles (caller
// retries next frame). The bounds query reads the renderer's ACTIVE scene, so
// the caller must make the effect's scene active before calling.
bool FrameCameraToEffect(renderer::RenderService& svc, renderer::Camera& cam, u32 actorId);

} // namespace whiteout::flakes::tools
