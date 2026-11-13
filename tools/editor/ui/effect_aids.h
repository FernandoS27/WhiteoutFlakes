#pragma once

// ============================================================================
// The Effects panel's aids for a Particle Emitter 2
// (EDIT_MODE_EFFECTS_DESIGN.md §7.2-§7.5): its texture as the runtime cuts it,
// one particle's life left to right, and the numbers and warnings. Each is a
// second face of a part of the form and writes what that part writes, one
// journal entry a gesture.
// ============================================================================

#include "edit/node_edits.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <utility>

namespace whiteout::flakes::tools {
class TextureThumbnailCache;
class ThumbnailPool;
}

namespace whiteout::flakes::edit {
class EditSession;
struct TrailFinding; // ribbon_forecast_view.h
}

namespace whiteout::flakes {

struct UiContext;
class EffectStage;
class MaterialPreviewPool;

class EffectAids {
public:
    EffectAids(UiContext& ctx, EffectStage& stage);
    ~EffectAids();

    /// Texture, Life and Numbers for @p node, a `PRE2`.
    void BuildPre2(edit::EditSession& session, u32 node);
    /// Material, the unrolled trail and Numbers for @p node, a ribbon (§7.6).
    void BuildRibbon(edit::EditSession& session, u32 node);
    /// Layers, Lanes and Numbers for @p node, a PopcornFX emitter (§7.6).
    void BuildCorn(edit::EditSession& session, u32 node);
    /// A StarCraft II trail's Warnings (EDIT_MODE_SC2_EFFECTS_DESIGN.md §12.8,
    /// §15.4): what its forecast found, each with the one edit that clears it.
    void BuildSc2Trail(edit::EditSession& session, u32 node, std::span<const edit::TrailFinding> findings);
    /// A StarCraft II particle system's shape (X2, D§3.3-§3.4): the Shell
    /// chip, and a spline's Joined, Smooth and its four, each one entry.
    void BuildSc2Shape(edit::EditSession& session, u32 node);
    /// A mesh emitter's (X3, D§3.5): Weight or Density, Pick sections and
    /// Paint, the sources each with remove and Paint on a copy, and what the
    /// game reads of them.
    void BuildSc2MeshSources(edit::EditSession& session, u32 node);
    /// Its Direction (X4, D§4): the launch rule, XY only, and what the rule
    /// makes of the shape; each one entry.
    void BuildSc2Direction(edit::EditSession& session, u32 node);
    /// Its Models (X5, D§7.1): Use Model, each model's row (a still, the path,
    /// remove), Add... through the Storage Explorer, Swap Y & Z and the random
    /// spin axis; each one entry.
    void BuildSc2Models(edit::EditSession& session, u32 node);
    /// Its Life (X6, D§8): five lanes, each the runtime's interpolation, with
    /// Mid, the links, the holds and the smoothing (`ui/effect_life_panel.cpp`).
    void BuildSc2Life(edit::EditSession& session, u32 node);
    /// Its flipbook (D§8.5): whether the material plays it, the grid and its
    /// walk, *Play as a flipbook* and the random start.
    void BuildSc2Flipbook(edit::EditSession& session, u32 node);
    /// Its *Pushed by* (X9, D§11.2): the model's fields that take its
    /// channels, each strength one `PhysicsEdit` a drag
    /// (`ui/effect_fields_panel.cpp`).
    void BuildSc2Fields(edit::EditSession& session, u32 node);
    /// Whether *Pushed by* asked for Physics since the last call.
    bool TakeShowInPhysics() {
        const bool asked = showInPhysics_;
        showInPhysics_ = false;
        return asked;
    }
    /// After the frame: what it asked to see is decoded, and the material
    /// still rendered. True when that touched the active scene.
    bool RenderOffscreen(f32 dt);
    /// Free the images while the device is alive.
    void Shutdown();

    /// `--ui-shot` only: the panel scrolled to Numbers.
    void ScrollToNumbersForShot() {
        scrollToNumbers_ = true;
    }
    /// `--ui-shot` only: the panel scrolled to a StarCraft II system's
    /// Flipbook (1), Life (2) or Pushed by (3).
    void ScrollToSc2PaneForShot(u8 pane) {
        shotPane_ = pane;
    }

private:
    void EnsureCaches();
    void BuildTexture(edit::EditSession& session, u32 node);
    void BuildLife(edit::EditSession& session, u32 node);
    void BuildNumbers(edit::EditSession& session, u32 node);
    void BuildRibbonMaterial(edit::EditSession& session, u32 node);
    void BuildTrail(edit::EditSession& session, u32 node);
    void BuildRibbonNumbers(edit::EditSession& session, u32 node);
    /// The frame's caches begun.
    void BeginFrame();
    /// Before a write: the gesture's "before", taken once.
    void Touch(edit::EditSession& session, u32 node);
    /// With the mouse up and nothing active, the gesture is one entry.
    void Settle(edit::EditSession& session);

    UiContext& ctx_;
    EffectStage& stage_;
    std::unique_ptr<tools::TextureThumbnailCache> paneCache_;
    std::unique_ptr<tools::TextureThumbnailCache> rowCache_;
    /// The ribbon material's still, as the Materials workspace's rows draw it.
    std::unique_ptr<MaterialPreviewPool> pool_;
    const void* cacheProvider_ = nullptr;
    u64 frame_ = 0;
    /// Models' stills, and a model the Storage Explorer handed back for a node.
    std::unique_ptr<tools::ThumbnailPool> modelStills_;
    const void* stillsProvider_ = nullptr;
    u64 stillsFrame_ = 0;
    bool stillsAsked_ = false;
    std::string pickedModel_;
    u32 pickedModelNode_ = ~0u;
    /// What the game's rule last did to a Models edit.
    u8 modelsNote_ = 0;

    // ---- The texture pane ----
    /// Head life, head decay, tail life, tail decay.
    u8 interval_ = 0;
    u8 channel_ = 0;
    bool flipbook_ = false;
    bool gridDrag_ = false;
    bool textureMissing_ = false;

    // ---- The Life strip, and the unrolled trail ----
    /// 1: the middle stop, 2: the end; 3 and 4: the trail's top and bottom;
    /// what the drag started from.
    u8 lifeDrag_ = 0;
    f32 lifeGrab_ = 0.0f;
    f32 lifeGrabY_ = 0.0f;
    /// A StarCraft II Life's: the lane a drag is on, and the links, the
    /// session's, set on selection.
    i32 lifeDragLane_ = -1;
    u32 lifeLinksNode_ = ~0u;
    bool lifeLinks_[4] = {};
    /// The flipbook cell a grid drag started on.
    i32 flipbookDragFrom_ = -1;
    /// *Pushed by*'s field under a drag, and its strength until the release;
    /// and its Show in Physics, which the panel acts on.
    bool showInPhysics_ = false;
    u32 fieldNode_ = ~0u;
    bool fieldEditing_ = false;
    f32 fieldStrength_ = 0.0f;
    /// A ribbon's warnings this frame, from the material pane.
    bool extraLayers_ = false;
    bool textureAnimation_ = false;
    bool noMaterial_ = false;

    bool scrollToNumbers_ = false;
    u8 shotPane_ = 0;

    // ---- One gesture across every aid ----
    std::optional<edit::NodeProps> before_;
    u32 gestureNode_ = ~0u;

    // ---- Numbers: the live count over the last five seconds ----
    std::deque<std::pair<f64, i32>> history_;
    u32 historyNode_ = ~0u;
    /// Whether the effect emits in no animation, by the document's generation.
    u64 emitsSerial_ = 0;
    u32 emitsGeneration_ = ~0u;
    u32 emitsNode_ = ~0u;
    bool neverEmits_ = false;
};

} // namespace whiteout::flakes
