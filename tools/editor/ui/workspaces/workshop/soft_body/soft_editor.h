#pragma once

// ============================================================================
// The Workshop's Soft Body (EDIT_MODE_SOFTBODY_DESIGN.md §4.2), drawn in the
// Workshop panel: which body, its name, its Region, its Lumps and its Effects.
//
// The model's soft bodies are listed first, each a group of meshes with its
// own effects, with *New soft body* beside them. With no body picked the panel
// is on the points being chosen: the ways to choose them (§5.1), the model's
// meshes to tick, what they count to, the lumps Make would give them (§6.2's
// proposal), and Make. With one: the same readouts of what was made, its
// meshes to tick in and out, each setting a Remake, the softness brush, *Fold
// small weights…*, its Problems rows and Remove. Each press is one undo step.
//
// The Effects list holds the body's effects in the order they run; under it
// are the picked one's settings (§8). A slider held shows in the view as it
// moves and is one undo step when it is let go (`edit::SoftEffectHold`).
// ============================================================================

#include "edit/list_picks.h"
#include "edit/soft_edits.h"
#include "ui/pick_lists.h"
#include "ui/row_names.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/physics/soft.h>

#include <string>
#include <vector>

namespace whiteout::flakes {

struct ToolFoot;
struct UiContext;
class SoftOverlay;

namespace edit {
class EditSession;
struct PhysicsProblem; // physics_problems.h
struct SoftReadout;
} // namespace edit

class SoftEditor {
public:
    SoftEditor(UiContext& ctx, SoftOverlay& overlay);
    ~SoftEditor();

    void Build(edit::EditSession& session, ToolFoot& foot);
    /// Delete: the picked effects, or the body, whichever list was the last
    /// thing clicked. False when neither was.
    bool Erase(edit::EditSession& session);
    /// F2: the name of the picked effect, or the body's, typed where it stands.
    void BeginRename(edit::EditSession& session);

private:
    void BuildPicker(edit::EditSession& session);
    void BuildChoosing(edit::EditSession& session, ToolFoot& foot);
    /// The points chosen made soft: the main button.
    void Make(edit::EditSession& session);
    /// *Meshes*: every mesh a body may hold, ticked while it is chosen or the
    /// body's. A tick chooses it, or with a body takes it in or out of the
    /// body as one edit. True when that edit was committed.
    bool BuildMeshes(edit::EditSession& session);
    void BuildBody(edit::EditSession& session);
    /// §5.3's count of a region, and §6.2's of its lumps.
    void BuildCount(const edit::SoftReadout& read);
    void BuildLumpLines(const edit::SoftReadout& read, bool made);
    void BuildBrush(edit::EditSession& session);
    void BuildInside(edit::EditSession& session);
    void BuildProblems(edit::EditSession& session);
    void BuildFold(edit::EditSession& session);
    /// §6.6's *follows within*, under the lumps.
    void BuildFollows(edit::EditSession& session);
    /// The list, *Add*, and the picked effect's settings. True when an edit
    /// was committed: the document moved under the caller.
    bool BuildEffects(edit::EditSession& session);
    /// The strip's animation and the bake (§11): Bake, Unbake, the clips that
    /// need it, the last bake's line. True when an edit was committed.
    bool BuildClip(edit::EditSession& session);
    /// What the widgets of one frame did to the effect they edit.
    struct Held {
        bool changed = false;
        bool active = false;
        bool operator()(bool wrote);
    };
    bool BuildEffect(edit::EditSession& session, const ::whiteout::models::wem::SoftBody& body,
                     const ::whiteout::models::wem::SoftEffect& effect);
    void BuildInflate(edit::EditSession& session, ::whiteout::models::wem::SoftEffect& value, Held& held);
    void BuildBulge(edit::EditSession& session, ::whiteout::models::wem::SoftEffect& value, Held& held);
    void BuildWobble(edit::EditSession& session, ::whiteout::models::wem::SoftEffect& value, Held& held);
    void BuildSquash(edit::EditSession& session, ::whiteout::models::wem::SoftEffect& value, Held& held);
    /// A Jiggle's kicks: each a place, a way and a strength. True when it committed.
    bool BuildKicks(edit::EditSession& session, const ::whiteout::models::wem::SoftBody& body);
    /// The colliders the body meets. True when it committed.
    bool BuildMeets(edit::EditSession& session);
    void BuildBlobify(edit::EditSession& session, const ::whiteout::models::wem::SoftBody& body,
                      ::whiteout::models::wem::SoftEffect& value, Held& held);
    void BuildMelt(edit::EditSession& session, ::whiteout::models::wem::SoftEffect& value, Held& held);
    void BuildRipple(edit::EditSession& session, ::whiteout::models::wem::SoftEffect& value, Held& held);
    /// True when *Swings* was changed: an edit of its own, committed.
    bool BuildJiggle(edit::EditSession& session, const ::whiteout::models::wem::SoftBody& body,
                     ::whiteout::models::wem::SoftEffect& value, Held& held);
    /// True when *Remake strands* was pressed or its sites were changed: an
    /// edit of its own, committed.
    bool BuildDrip(edit::EditSession& session, const ::whiteout::models::wem::SoftBody& body,
                   ::whiteout::models::wem::SoftEffect& value, Held& held);
    void BuildPlace(edit::EditSession& session, ::whiteout::models::wem::SoftEffect& value, Held& held);
    void BuildAxisBone(edit::EditSession& session, u32& bone, Held& held);
    /// The body made again with what the panel's fields hold.
    void Remake(edit::EditSession& session);
    void RemoveBody(edit::EditSession& session, u32 id);
    void RenameBody(edit::EditSession& session, u32 id, const std::string& name);
    /// @p ids out of the panel's body, as one step.
    void RemoveEffects(edit::EditSession& session, const std::vector<u32>& ids);
    void RenameEffect(edit::EditSession& session, u32 id, const std::string& name);
    /// The picked effects' ids, in the order they run.
    std::vector<u32> PickedEffects(const ::whiteout::models::wem::SoftBody& body) const;
    /// The body made again as @p settings, and the status line saying what was
    /// made and what lost its bake to it.
    void RemakeAs(edit::EditSession& session, const ::whiteout::models::wem::SoftBody& settings);

    /// A kick's strength while its slider is held: written when it is let go.
    u32 kickHeld_ = 0;
    f32 kickStrength_ = 0.0f;
    /// The picked site's own thickness, likewise.
    bool siteHeld_ = false;
    f32 siteThickness_ = 0.0f;
    /// Adds to the status line that @p unbaked animations went back to their
    /// source and need the bake again: an edit that numbers the lumps again
    /// takes a clip's whole bake with it, and says so.
    void SayUnbaked(u32 unbaked);
    /// *Make the lumps real bones*, confirmed: the animations that need the
    /// bake get it first, and `MakeBones` follows once it has landed.
    void StartBones(edit::EditSession& session);
    /// The bodies made bones, once nothing needs the bake. Whether it
    /// committed.
    bool MakeBones(edit::EditSession& session);
    /// The strip's animation played: what was just added is seen moving.
    void Play(edit::EditSession& session);

    UiContext& ctx_;
    SoftOverlay& overlay_;
    /// The body's settings as the fields hold them, for the body `editingFor_`
    /// names; they follow the document while no field is held.
    u32 editingFor_ = 0;
    bool held_ = false;
    /// How tall the panel's body last stood, whole: what a frame cut short by
    /// a commit is padded to.
    f32 height_ = 0.0f;
    /// Whether the chosen points can be made a body, asked when the choice or
    /// the document moves: it counts the region.
    u64 refusalFor_ = ~0ull;
    const char* refusal_ = nullptr;
    std::string name_;
    /// Why the name last typed was not taken, a catalog key, or null.
    const char* nameWhy_ = nullptr;
    f32 blend_ = 0.15f;
    int detail_ = 0;
    /// The picked effect's name as its field holds it.
    u32 effectNameFor_ = 0;
    const char* effectNameWhy_ = nullptr;
    u32 shownEffect_ = 0; ///< The effect whose section was last brought into view.
    /// A Melt's end, read for `meltFor_`: how deep it is over the body's height.
    f32 meltDepth_ = -1.0f;
    u64 meltFor_ = ~0ull;
    bool effectNameHeld_ = false;
    std::string effectName_;
    /// A widget of the picked effect's is held this frame.
    bool effectActive_ = false;
    /// Where the strip's clip stands with the bake, and the clips that need
    /// it, found when the document moves: each asks for the inputs' hash.
    u64 bakeFor_ = ~0ull;
    edit::SoftBakeState clipState_ = edit::SoftBakeState::None;
    std::vector<u32> toBake_;
    /// The session whose *Make the lumps real bones* waits for its bake, or 0.
    u64 bonesFor_ = 0;
    /// The body's Problems rows, found when the document moves.
    u64 problemsFor_ = ~0ull;
    std::vector<edit::PhysicsProblem> problems_;
    /// The body's own parts (§5.4's *Rides rigidly*), found when the document moves.
    u64 partsFor_ = ~0ull;
    std::vector<edit::SoftOwnPart> parts_;
    /// The part *Rides* was refused of, and where the document stood then.
    ::whiteout::models::wem::SoftPart rideRefused_;
    u64 rideRefusedAt_ = ~0ull;
    /// Per effect of the body shown, the animations that place a span of it.
    u64 placedFor_ = ~0ull;
    std::vector<u32> placedIn_;
    /// *Meshes*' rows, found when the document, the choice or the body moves:
    /// each mesh, whether the view offers it and holds it whole, and how many
    /// of its points are chosen.
    struct RowsKey {
        u64 session = 0;
        u32 generation = ~0u;
        u32 selection = ~0u;
        u32 body = ~0u;
        bool operator==(const RowsKey&) const = default;
    };
    RowsKey rowsFor_;
    std::vector<edit::SoftMeshRow> rows_;
    std::vector<u8> rowOffered_, rowWhole_;
    std::vector<std::string> rowNames_;
    /// Why the last tick of *Meshes* was not taken, a catalog key, and the
    /// rows it was about.
    const char* meshesWhy_ = nullptr;
    std::vector<u32> rowChosen_;
    ui::TickList meshTicks_;
    /// The two lists of names, by id, and the effects picked beside the one
    /// the panel is on, by place in the list.
    ui::RowNames bodyNames_, effectNames_;
    edit::ListPicks effectPicks_;
    ui::TickList effectTicks_;
    /// *By material*'s boxes, and how much of each material is chosen.
    ui::TickList materialTicks_;
    RowsKey materialsFor_;
    std::vector<u8> materials_;
};

} // namespace whiteout::flakes
