#pragma once

// ============================================================================
// Rig's panel, one column (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.1): where new
// bodies go and when that ragdoll starts; the four tools -- Body, Joint, Field,
// Auto ragdoll -- each a toggle, and the lit one's rows; the pick's fields; the
// rigid rows of Problems. A tool stays lit until Esc, a click on it, or the
// wheel's *Put the tool down*.
// ============================================================================

#include "edit/physics_ragdoll.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/physics/physics.h>

#include <vector>

namespace whiteout::flakes {

struct UiContext;
class PhysicsInspector;
class PhysicsOverlay;
class PhysicsRibbon;

namespace edit {
class EditSession;
enum class PhysicsTool : u8; // physics_click.h
} // namespace edit

class PhysicsRigPanel {
public:
    PhysicsRigPanel(UiContext& ctx, PhysicsOverlay& overlay, PhysicsRibbon& ribbon, PhysicsInspector& inspector);

    void Build(edit::EditSession& session);
    /// The lit tool: the Create tool's, or Auto ragdoll's section.
    edit::PhysicsTool Lit() const;
    /// Auto ragdoll lit, or put down: its section, where the points are the
    /// plan (R§8.1).
    void LightAuto(bool on);
    /// @p which's button or key pressed: lit, or put down when it is already.
    void Press(edit::EditSession& session, edit::PhysicsTool which);
    /// Whether Auto ragdoll's section showed last frame, where a right click
    /// leaves the points be (R§9.1).
    bool RagdollShowing() const {
        return ragdollShowing_;
    }
    /// Auto ragdoll's Apply, Enter (R§8.1): Build into a new rig, else Update
    /// the chosen one, from the points and the form.
    void ApplyRagdoll();
    /// The section put away while another mode shows.
    void Leave();

private:
    /// *New bodies join*, *Starts* under a new ragdoll, and what the start
    /// means in this game (§5.5).
    void BuildJoinRow(edit::EditSession& session);
    /// The four tools and the lit one's rows (§5.2).
    /// Under StarCraft II's *None*: what the State means there, and what lets
    /// the bodies go in Death -- one Evt_Simulate key, or a death model.
    void BuildNoneLines(edit::EditSession& session);
    void BuildShelf(edit::EditSession& session);
    void BuildBodyForm(edit::EditSession& session);
    /// Body's *More ▾*: what a body starts as, and the rare ways to make one.
    void BuildBodyMore(edit::EditSession& session);
    void BuildJointForm(edit::EditSession& session);
    /// The force fields' kinds and volumes (R§25.3).
    void BuildForceForm(edit::EditSession& session);
    void BuildRagdollTab(edit::EditSession& session);

    UiContext& ctx_;
    PhysicsOverlay& overlay_;
    PhysicsRibbon& ribbon_;
    PhysicsInspector& inspector_;
    /// The frame the panel last drew, and whose tab: Rig opened anew lights
    /// Body where there are no bodies.
    int drawnFrame_ = -1;
    u64 drawnSession_ = 0;
    bool autoLit_ = false;
    /// The tallest the lit tool's rows have been, which the others keep.
    f32 rowsHeight_ = 0.0f;
    // Auto ragdoll's section: its form, read from the ragdoll it was chosen
    // on, and its plan, made again when the points, the form or the document
    // move.
    bool ragdollShowing_ = false;
    ::whiteout::models::wem::RagdollRecipe recipe_;
    ::whiteout::models::wem::RigStart start_ = ::whiteout::models::wem::RigStart::OnDeath;
    u32 recipeRig_ = ~0u;
    bool applyAsClick_ = false;
    std::vector<u32> applied_;
    /// The points last frame, which Symmetric mirrors the change against.
    std::vector<u32> pointsSeen_;
    struct PlanKey {
        u64 session = 0;
        u32 generation = ~0u;
        u32 rig = ~0u;
        std::vector<u32> bones;
        std::vector<u8> recipe;
        bool operator==(const PlanKey&) const = default;
    } planKey_;
    edit::RagdollPlan plan_;
};

} // namespace whiteout::flakes
