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
#include <utility>

namespace whiteout::flakes::tools {
class TextureThumbnailCache;
}

namespace whiteout::flakes::edit {
class EditSession;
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
    /// After the frame: what it asked to see is decoded, and the material
    /// still rendered. True when that touched the active scene.
    bool RenderOffscreen(f32 dt);
    /// Free the images while the device is alive.
    void Shutdown();

    /// `--ui-shot` only: the panel scrolled to Numbers.
    void ScrollToNumbersForShot() {
        scrollToNumbers_ = true;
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
    /// A ribbon's warnings this frame, from the material pane.
    bool extraLayers_ = false;
    bool textureAnimation_ = false;
    bool noMaterial_ = false;

    bool scrollToNumbers_ = false;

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
