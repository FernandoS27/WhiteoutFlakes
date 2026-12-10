#pragma once

// ============================================================================
// The IK section of a node's panel (EDIT_MODE_LIMB_IK_DESIGN.md §3.2, L6), for
// a joint of a chain, its goal or its pole. IK is set up in the Nodes
// workspace's Edit tab alone (EDIT_MODE_IK_SOLVERS_DESIGN.md §18): added
// through a window that offers every kind and its settings, its kind, chain,
// controls and settings changed, removed. The Animations panel draws what is
// keyed per animation (the weight, the switch, Fit and Bake) and a way to the
// setup. One section, so the two never say different things.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <memory>
#include <string>
#include <vector>

namespace whiteout::models::wem {
struct IkPhysics;
}

namespace whiteout::flakes {

namespace edit {
class EditSession;
struct IkReport;
}
struct UiContext;

class IkSection {
public:
    /// Which panel draws it: Animations keys the weight at the playhead; Nodes
    /// has no playhead, and IK added there starts off in every animation.
    enum class Host : u8 { Animations, Nodes };

    IkSection(UiContext& ctx, Host host);
    ~IkSection();

    /// The section for @p node, nothing where no stage reads it and none can
    /// be added. An action runs once the section is drawn, since it may
    /// renumber nodes: true when one ran, and the caller draws nothing after.
    bool Build(edit::EditSession& session, u32 node);
    /// The section's window, drawn by its panel every frame: Fit and Bake's
    /// (the animations to run over, the keys, a dry run's miss per clip, then
    /// Apply) in Animations, *Add IK*'s in Nodes.
    void BuildWindow(edit::EditSession& session);

private:
    /// *Add IK*'s window: the kind, best match first picked, its chain, its
    /// controls and settings, then Add.
    struct AddWindow;
    void OpenAdd(edit::EditSession& session, u32 node);
    void BuildAddWindow(edit::EditSession& session);

    UiContext& ctx_;
    Host host_;

    /// The stage Fit or Bake runs over, and which of the two it is.
    u32 stage_ = ~0u;
    bool bake_ = false;
    bool open_ = false;
    /// Per clip of the document, whether it is picked; the name filter.
    std::vector<u8> picked_;
    std::string filter_;
    i32 keys_ = 0; ///< 0 fewest, 1 as the animation.
    bool remove_ = false;
    std::vector<edit::IkReport> report_;
    /// The weight slider's value while it is dragged; it keys on release.
    f32 weightDraft_ = 0.0f;
    bool weightHeld_ = false;
    /// An Aim's limit and each joint's stiffness, while a slider of them is
    /// dragged; written on release.
    f32 aimLimitDraft_ = 0.0f;
    std::vector<f32> aimDraft_;
    bool aimHeld_ = false;
    /// Each joint's stiffness, the same way.
    std::vector<f32> stiffDraft_;
    bool stiffHeld_ = false;
    /// The chain's most stretch, stiffness, damping and weight while a slider
    /// of them is dragged; written on release.
    f32 giveDraft_[4] = {};
    bool giveHeld_ = false;
    /// What the last IK change left (how far IK misses the pose), shown until
    /// the document, the stage or the playhead moves on.
    std::string note_;
    u32 noteGeneration_ = ~0u, noteStage_ = ~0u, noteClip_ = ~0u, noteMs_ = ~0u;
    std::unique_ptr<AddWindow> add_;
};

/// How an IK chain gives, and its physics, as rows
/// (EDIT_MODE_IK_SOLVERS_DESIGN.md §17, §19): how it takes a pull, then what
/// that way reads. Edits @p give; true where it is to be written now, a way
/// picked or a slider let go. @p editing turns true while a slider is held.
bool GiveRows(models::wem::IkPhysics& give, bool& editing);

} // namespace whiteout::flakes
