#pragma once

// ============================================================================
// The Physics wheel's rings (EDIT_MODE_PHYSICS_REDESIGN.md §9), device-free:
// the Mesh wheel's pattern (`mesh_wheel_commands.h`), one ring per kind of
// primary, chosen when it opens (§9.3).
//
// Five directions mean the same in every ring (§9.2), so they are learnt once:
//
//   N  the ring's main verb;     S  Pick >, keys 1-4's filter;
//   SW Select from List;         W  Select >;         NW View >.
//
// NE, E and SE are the ring's own. A direction whose verb a later phase
// builds is left empty, so no direction ever moves. A verb that acts on only
// some of the selection says how many (§5.5).
//
// Select >'s and View >'s verbs are here too, so the keys and the wheel run
// the same ones.
// ============================================================================

#include "edit/physics_create.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_tune.h"
#include "edit/physics_select.h"
#include "edit/physics_tune.h"
#include "icon.h"
#include "wheel_check.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::i18n {
struct FormatArg;
}

namespace whiteout::flakes::edit {

/// Each kind's glyph, the Create tab's and the wheel's alike.
ui::Icon ShapeKindIcon(wem::PhysicsShapeKind kind);
ui::Icon JointKindIcon(wem::JointKind kind);
ui::Icon SetupKindIcon(SetupKind kind);
ui::Icon ForceKindIcon(wem::ForceKind kind);
ui::Icon ForceVolumeIcon(wem::ForceVolume volume);
/// Each mode's glyph and name, the ribbon's Mode group's and the wheel's alike.
ui::Icon PhysicsModeIcon(PhysicsMode mode);
const char* PhysicsModeKey(PhysicsMode mode);

/// Which ring a right click opens (§9.3). Cloth has three of its own
/// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §9): a cloth's, a collider's, and its
/// empty one.
enum class PhysicsRing : u8 { Empty, Bone, Body, Joint, Test, Force, Cloth, Collider, ClothEmpty };
/// @p selection's ring: Test while the preview plays, else its primary's. A
/// ragdoll's is a body's, its members being what it acts on; a force field's
/// its own (§25.3). In Cloth a cloth's and a collider's are theirs, and any
/// other's is Cloth's empty one; elsewhere a cloth's or a collider's is the
/// empty one.
PhysicsRing PhysicsRingOf(const PhysicsSelection& selection, bool playing, PhysicsMode mode = PhysicsMode::Rig);
/// Cloth, Collider and ClothEmpty.
constexpr bool IsClothRing(PhysicsRing ring) {
    return ring == PhysicsRing::Cloth || ring == PhysicsRing::Collider || ring == PhysicsRing::ClothEmpty;
}

/// A second ring, in `WheelPopup`'s numbering: 0 is none.
enum class PhysicsSubmenu : u8 {
    None = 0,
    Pick,
    Select,
    View,
    Ragdoll,
    Body,   ///< The six kinds, each arming the Create tool.
    Joint,  ///< The six kinds, each arming the Join pick.
    Test,
    BodyAs, ///< The six kinds, each a body on the picked bones.
    Kind,   ///< A picked joint's kind.
    State,
    Material,
    Setups,
    RagdollPoints, ///< The bone ring's: add, remove, build from these.
    Shape,         ///< The body ring's: change to, add, remove.
    Range,         ///< The joint ring's presets.
    PivotAxes,     ///< The joint ring's Pivot & axes.
    Fit,           ///< The body ring's: to skin, to mesh selection, to bone length, grow, shrink, clear overlaps.
    TestStart,     ///< The test ring's Start from: rest, the Death clip, a clip.
    TestDrop,      ///< The test ring's Drop: heights and Random tilt.
    Force,         ///< The four field kinds, each arming the Create tool; the volumes.
    TestWorld,     ///< The world's forces: the wind, a blast (§25.4).
    ForceKind,     ///< The force ring's: the picked fields' kind.
    ForceVolume,   ///< The force ring's: the picked fields' volume.
    ClothFeel,      ///< The cloth ring's presets.
    ClothHang,      ///< The cloth ring's Pin, Free and By the rule.
    ClothColliders, ///< Fit on click, From bodies, and what Draw draws.
    ClothChoose,    ///< Cloth's empty ring's ways to choose faces.
    UsedBy,         ///< The collider ring's: each cloth, ticked while it uses it.
    TestRagdolls,   ///< The test ring's: what is let go.
    Count,
};

/// Select >'s verbs (§9.4), each a new selection made from the old.
enum class PhysicsSelectVerb : u8 {
    All,
    None,
    Invert,
    AllBodies,
    AllJoints,
    Chain,
    Parent,
    Child,
    Previous,
    Next,
    Holding, ///< A joint's holding body.
    Held,    ///< A joint's held body.
    Both,    ///< Both of a joint's bodies.
    WithProblems, ///< What Problems names (§15): the host's, which finds them.
    Count,
};
/// The selection @p verb makes from @p selection, through @p filter where it
/// takes every pick; nothing when it has nothing to make.
std::optional<std::vector<PhysicsPick>> SelectedBy(const wem::Model& model, const PhysicsSelection& selection,
                                                   u8 filter, PhysicsSelectVerb verb);

/// View >'s verbs, and H's, I's and Show all's (§12.6).
enum class PhysicsViewVerb : u8 { Hide, Isolate, ShowAll };
/// @p verb on @p view's hidden records. False when it changed nothing.
bool ApplyView(const wem::Model& model, const PhysicsSelection& selection, PhysicsViewVerb verb,
               PhysicsViewOptions& view);

/// What an entry runs, one id space over every ring. The rows that name
/// something carry which one as the argument (@ref PackPhysicsWheel).
enum class PhysicsWheelCommand : u8 {
    None = 0,
    AddBody,     ///< In the last kind.
    AddBodyAs,   ///< A `PhysicsShapeKind`, made the last kind.
    ArmBody,     ///< A `PhysicsShapeKind`: the Create tool.
    ArmJoin,     ///< A `JointKind`: the Join pick.
    Join,        ///< Join the selected, in the last joint kind.
    Ragdoll,     ///< A `RagdollCommand`.
    Fit,
    Mirror,
    Delete,
    Lock,        ///< 1 locks, 0 unlocks.
    Retype,      ///< A `JointKind`.
    SetState,    ///< A `BodyState`.
    SetMaterial, ///< A StarCraft II preset.
    Collide,     ///< 1 on, 0 off.
    Setup,       ///< A `SetupKind`.
    OpenSetups,  ///< The Create tab, at its Setups.
    Play,        ///< Play, or pause.
    Reset,
    Filter,      ///< A `PhysicsPickFilter`.
    List,        ///< Select from List.
    Select,      ///< A `PhysicsSelectVerb`.
    View,        ///< A `PhysicsViewVerb`.
    Frame,
    FrameAll,
    ShowJoints,
    ShowCloth,
    ShowDrivers,
    ChangeShape, ///< A `PhysicsShapeKind`, for the active shape.
    AddShape,    ///< In the last body kind.
    RemoveShape, ///< The active shape.
    Range,       ///< A `RangePreset`.
    Reframe,     ///< A `JointFrameOp`.
    FitMesh,       ///< Fit to the Mesh workspace's picked vertices.
    FitBoneLength,
    Scale,         ///< 1 grows by a tenth, 0 shrinks.
    ClearOverlaps,
    Balance,
    FromAnimation, ///< Range from every clip, the margin 10°.
    Symmetric,     ///< The switch.
    TestStart,     ///< A `PhysicsTestOptions::Start`.
    TestClip,      ///< A clip to start from.
    TestDrop,      ///< Units.
    TestRandomTilt,
    TestSpeed,     ///< 0 full, 1 half, 2 a quarter.
    TestFloor,
    ArmForce,       ///< A `wem::ForceKind`: the Create tool, in the last volume.
    ForceVolume,    ///< A `wem::ForceVolume`: what the Create tool draws next.
    SetForceKind,   ///< A `wem::ForceKind`, for the picked fields.
    SetForceVolume, ///< A `wem::ForceVolume`, for the picked fields.
    Wind,           ///< The switch.
    Blast,          ///< Now.
    BlastAtStart,   ///< The switch.
    Mode,           ///< A `PhysicsMode`.
    RigFromStage,   ///< A pose stage's index: *Rig from Stage* over it.
    ToolDown,       ///< Rig's lit tool put down.
    FitBones,       ///< Fit to the bone's own vertices.
    NewCloth,       ///< Faces, armed, for a new cloth.
    ClothFaces,     ///< The picked cloth's *Faces…*.
    ClothRemake,
    ClothDelete,
    ClothPreset,    ///< A `wem::Sc2ClothPresets` index, for the picked cloth.
    Brush,          ///< 1 the pin brush, 0 the free brush: on, or off.
    PinsByRule,     ///< The picked cloth's recipe's pins again.
    FitOnClick,     ///< The switch, opening Collide.
    FromBodies,     ///< The switch, opening Collide.
    DrawCollider,   ///< A `ColliderShape`, drawn by hand.
    UsedBy,         ///< A cloth's id: whether it uses the picked collider, flipped.
    ChooseWay,      ///< 0 *By bone*, 1 the face brush, 2 Through: the switch.
    ChooseCommand,  ///< An `ElementCommand` over the faces chosen.
    TestRagdolls,   ///< A `PhysicsTestOptions::Ragdolls`.
    TestLoop,       ///< The switch.
    Count,
};

/// A command and its argument in one `WheelEntry::id`.
constexpr u32 PackPhysicsWheel(PhysicsWheelCommand command, u32 arg = 0) {
    return (static_cast<u32>(command) << 24) | (arg & 0x00FFFFFFu);
}
constexpr PhysicsWheelCommand PhysicsWheelCommandOf(u32 id) {
    return static_cast<PhysicsWheelCommand>(id >> 24);
}
constexpr u32 PhysicsWheelArgOf(u32 id) {
    return id & 0x00FFFFFFu;
}

/// How many of the selection's picks a verb acts on (§5.5): `Resolve`'s
/// `applied` of `of`.
struct PhysicsReach {
    u32 applied = 0;
    u32 of = 0;
};

/// Everything a ring reads, so the test needs no ImGui and no session.
struct PhysicsWheelState {
    /// Looks a catalog key up. The identity by default, which is what the
    /// test uses: it compares ids and states, never text.
    const char* (*tr)(const char* key) = [](const char* key) { return key; };
    /// A catalog value with its arguments in (i18n::FormatArgs): "3 of 5"
    /// on a verb that acts on part of the selection. None leaves it out.
    std::string (*format)(const char* key, std::span<const i18n::FormatArg> args) = nullptr;

    PhysicsRing ring = PhysicsRing::Empty;
    PhysicsReach bones, bodies, joints, records;
    bool playing = false;
    u8 filter = kPickEverything;
    /// The Create tab's last kinds; a joint kind of `Count` is By role.
    wem::PhysicsShapeKind bodyKind = wem::PhysicsShapeKind::Capsule;
    wem::JointKind jointKind = wem::JointKind::Count;
    wem::ForceKind forceKind = wem::ForceKind::Radial;
    wem::ForceVolume forceVolume = wem::ForceVolume::Sphere;
    /// The primary force field's kind and volume.
    wem::ForceKind fieldKind = wem::ForceKind::Radial;
    wem::ForceVolume fieldVolume = wem::ForceVolume::Sphere;
    bool showJoints = true;
    bool showCloth = true;
    bool showDrivers = true;
    bool anyHidden = false;
    PhysicsMode mode = PhysicsMode::Rig;
    /// A Rig tool is lit: every ring's list ends with *Put the tool down*.
    bool toolLit = false;
    /// Why each verb cannot run, as a catalog key; null when it can.
    const char* addBody = nullptr;
    /// Why there is no figure to build from.
    const char* ragdoll = nullptr;
    /// The Ragdoll tab's chosen ragdoll exists.
    bool hasRagdoll = false;
    /// Select >'s verbs that have something to select.
    std::array<bool, static_cast<usize>(PhysicsSelectVerb::Count)> selectable{};
    /// The primary's: a body's state and preset, a joint's kind and collision.
    BodyState state = BodyState::Custom;
    u32 material = ~0u;
    wem::JointKind kind = wem::JointKind::Count;
    bool collide = false;
    /// Every picked record is locked.
    bool locked = false;
    /// The primary body's active shape's kind, and how many shapes it has.
    wem::PhysicsShapeKind shapeKind = wem::PhysicsShapeKind::Capsule;
    u32 shapes = 0;
    /// The Test's options, and the model's clips by index and name.
    PhysicsTestOptions test;
    std::vector<std::pair<u32, std::string>> clips;
    /// The model's Ragdoll pose stages, Setups' *Rig from stage* rows: each
    /// one's index and name, and why it cannot be made a rig (null when it can).
    struct StageRow {
        u32 index = 0;
        std::string name;
        const char* refusal = nullptr;
    };
    std::vector<StageRow> stages;
    /// The Mesh workspace has vertices picked; Symmetric is on.
    bool meshPicks = false;
    bool symmetric = false;
    /// Why each Pivot & axes operation cannot run on the primary joint.
    std::array<const char*, static_cast<usize>(JointFrameOp::Count)> reframe{};
    /// What the session's profile carries (`OffersFor`), and one Warcraft III
    /// unit in the document's (`EditSize`): what a drop height reads in.
    PhysicsOffers offers;
    f32 unit = 1.0f;
    /// Cloth's (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §9): whether the picked
    /// cloth has a recipe and painted pins, and the preset its values are; the
    /// brush, 1 pin and 2 free; Collide's and Faces' switches, and the
    /// collider kind Draw has armed.
    bool clothRecipe = false;
    bool pinsPainted = false;
    std::optional<u32> clothPreset;
    u8 brush = 0;
    bool fitOnClick = false;
    bool fromBodies = false;
    bool byBone = false;
    bool faceBrush = false;
    bool through = false;
    std::optional<ColliderShape> drawing;
    /// Each cloth by id and name, and whether it uses the picked collider.
    struct ClothRow {
        u32 id = 0;
        std::string name;
        bool uses = false;
    };
    std::vector<ClothRow> cloths;
    /// The Test's *The whole model* is offered: StarCraft II and Heroes.
    bool wholeModel = false;
};

/// One sector or row, finished: labels and notes already looked up.
struct PhysicsWheelItem {
    ui::Icon icon = ui::Icon::None;
    std::string label;
    bool enabled = true;
    /// Said beside the pointer while hovered: why it is refused, or "3 of 5".
    std::string note;
    tools::WheelCheck check = tools::WheelCheck::None;
    PhysicsSubmenu opens = PhysicsSubmenu::None;
    u32 id = 0;
    bool sticky = false;
};

/// A ring: its sectors, then the list rows under it.
struct PhysicsWheelRing {
    std::vector<PhysicsWheelItem> items;
    i32 sectors = 0;
};

/// The ring @p state.ring opens, and the second rings.
PhysicsWheelRing BuildPhysicsRing(const PhysicsWheelState& state);
PhysicsWheelRing BuildPhysicsSubmenu(PhysicsSubmenu submenu, const PhysicsWheelState& state);

} // namespace whiteout::flakes::edit
