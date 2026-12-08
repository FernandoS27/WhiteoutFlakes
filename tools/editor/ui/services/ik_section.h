#pragma once

// ============================================================================
// The IK section of a node's panel (EDIT_MODE_LIMB_IK_DESIGN.md §3.2, L6), for
// a joint of a chain, its goal or its pole. The Animations panel draws it with
// what is keyed per animation (the weight, the switch, Fit and Bake); the Nodes
// workspace's Edit tab draws the setup alone: IK added, its kind, its chain,
// its controls, removed. One section, so the two never say different things.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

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
    /// Fit and Bake's window: the animations to run over, the keys, a dry
    /// run's miss per clip, then Apply. Animations only.
    void BuildWindow(edit::EditSession& session);

private:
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
    /// An Aim's limit, then each joint's share, while a slider of them is
    /// dragged; written on release.
    std::vector<f32> aimDraft_;
    bool aimHeld_ = false;
    /// What the last IK change left (how far IK misses the pose), shown until
    /// the document, the stage or the playhead moves on.
    std::string note_;
    u32 noteGeneration_ = ~0u, noteStage_ = ~0u, noteClip_ = ~0u, noteMs_ = ~0u;
};

} // namespace whiteout::flakes
