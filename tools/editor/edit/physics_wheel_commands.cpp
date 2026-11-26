#include "edit/physics_wheel_commands.h"

#include "edit/element_selection.h"
#include "edit/physics_list.h"

#include <whiteout/models/wem/physics/materials.h>

#include <algorithm>
#include <cstdio>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

using C = PhysicsWheelCommand;
using S = PhysicsSelectVerb;
using Kind = PhysicsPick::Kind;
using tools::WheelCheck;

/// Builds one ring's items with the state's lookup at hand.
struct Ring {
    const PhysicsWheelState& state;
    PhysicsWheelRing out;

    const char* T(const char* key) const {
        return state.tr(key);
    }
    PhysicsWheelItem& Add(ui::Icon icon, const char* key, u32 id, bool enabled = true) {
        PhysicsWheelItem item;
        item.icon = icon;
        item.label = T(key);
        item.id = id;
        item.enabled = enabled;
        out.items.push_back(std::move(item));
        return out.items.back();
    }
    /// A verb over the selection: refused with @p refusal, else "3 of 5" when
    /// it acts on only some of it (§5.5).
    PhysicsWheelItem& Verb(ui::Icon icon, const char* key, u32 id, const PhysicsReach& reach,
                           const char* refusal = nullptr) {
        const char* why = refusal != nullptr ? refusal : reach.applied == 0 ? "physics.refused.no_picks" : nullptr;
        PhysicsWheelItem& item = Add(icon, key, id, why == nullptr);
        if (why != nullptr) {
            item.note = T(why);
        } else if (reach.applied < reach.of) {
            char text[96];
            std::snprintf(text, sizeof text, T("physics.wheel.of"), static_cast<int>(reach.applied),
                          static_cast<int>(reach.of));
            item.note = text;
        }
        return item;
    }
    PhysicsWheelItem& Opens(ui::Icon icon, const char* key, PhysicsSubmenu submenu, bool enabled = true) {
        PhysicsWheelItem& item = Add(icon, key, 0, enabled);
        item.opens = submenu;
        return item;
    }
    /// A toggle: its pip, and it stays up so a second can follow.
    PhysicsWheelItem& Toggle(ui::Icon icon, const char* key, u32 id, bool on) {
        PhysicsWheelItem& item = Add(icon, key, id);
        item.check = on ? WheelCheck::On : WheelCheck::Off;
        item.sticky = true;
        return item;
    }
    /// A direction this ring leaves empty, so the rest keep theirs.
    void Empty() {
        PhysicsWheelItem item;
        item.enabled = false;
        out.items.push_back(std::move(item));
    }
    void EndSectors() {
        out.sectors = static_cast<i32>(out.items.size());
    }
    /// S, SW, W and NW, which every ring shares (§9.2).
    void Shared() {
        Opens(ui::Icon::PickBodies, "physics.wheel.pick", PhysicsSubmenu::Pick);
        Add(ui::Icon::List, "physics.list.open", PackPhysicsWheel(C::List));
        Opens(ui::Icon::Pointer, "ribbon.group.selection", PhysicsSubmenu::Select);
        Opens(ui::Icon::Visible, "viewport.section.view", PhysicsSubmenu::View);
        EndSectors();
    }
    void Select(ui::Icon icon, const char* key, S verb) {
        const bool can = state.selectable[static_cast<usize>(verb)];
        PhysicsWheelItem& item = Add(icon, key, PackPhysicsWheel(C::Select, static_cast<u32>(verb)), can);
        if (!can)
            item.note = T("physics.wheel.select.nothing");
    }
    /// The Test's speeds, the one it plays at checked.
    void SpeedRows() {
        static constexpr const char* kSpeeds[] = {"physics.test.speed_full", "physics.test.speed_half",
                                                  "physics.test.speed_quarter"};
        for (u32 s = 0; s < 3; ++s) {
            const f32 speed = s == 0 ? 1.0f : s == 1 ? 0.5f : 0.25f;
            PhysicsWheelItem& item = Add(ui::Icon::Play, kSpeeds[s], PackPhysicsWheel(C::TestSpeed, s));
            item.check = state.test.speed == speed ? WheelCheck::On : WheelCheck::Off;
            item.sticky = true;
        }
    }
    void PlayRow() {
        Add(state.playing ? ui::Icon::Pause : ui::Icon::Play, state.playing ? "physics.pause" : "physics.play",
            PackPhysicsWheel(C::Play));
    }
};

void AddPicks(std::vector<PhysicsPick>& to, const PhysicsPick& pick) {
    if (std::find(to.begin(), to.end(), pick) == to.end())
        to.push_back(pick);
}

/// What Simulate leaves live (bake design §3.1): picking, selecting, the view
/// and the mode. The other modes' verbs edit records, which Simulate only
/// switches.
bool LiveInSimulate(const PhysicsWheelItem& item) {
    if (item.opens != PhysicsSubmenu::None)
        return item.opens == PhysicsSubmenu::Pick || item.opens == PhysicsSubmenu::Select ||
               item.opens == PhysicsSubmenu::View;
    switch (PhysicsWheelCommandOf(item.id)) {
    case C::None:
    case C::Filter:
    case C::List:
    case C::Select:
    case C::View:
    case C::Frame:
    case C::FrameAll:
    case C::ShowJoints:
    case C::ShowCloth:
    case C::ShowDrivers:
    case C::Symmetric:
    case C::Mode:
        return true;
    default:
        return false;
    }
}

/// The Test's own: running it, how it starts, and the world it runs in.
bool OfTest(const PhysicsWheelItem& item) {
    if (item.opens != PhysicsSubmenu::None)
        return item.opens == PhysicsSubmenu::Test || item.opens == PhysicsSubmenu::TestStart ||
               item.opens == PhysicsSubmenu::TestDrop || item.opens == PhysicsSubmenu::TestWorld ||
               item.opens == PhysicsSubmenu::TestRagdolls;
    switch (PhysicsWheelCommandOf(item.id)) {
    case C::Play:
    case C::Reset:
    case C::TestStart:
    case C::TestClip:
    case C::TestDrop:
    case C::TestRandomTilt:
    case C::TestSpeed:
    case C::TestFloor:
    case C::Wind:
    case C::Blast:
    case C::BlastAtStart:
    case C::TestRagdolls:
    case C::TestLoop:
        return true;
    default:
        return false;
    }
}

/// Rig keeps every verb, and Cloth its own rings'; Cloth and Test the view's
/// and the Test's elsewhere; Simulate the view's alone
/// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §9).
PhysicsWheelRing InMode(PhysicsWheelRing ring, const PhysicsWheelState& state) {
    if (state.mode == PhysicsMode::Rig || (state.mode == PhysicsMode::Cloth && IsClothRing(state.ring)))
        return ring;
    const bool test = state.mode != PhysicsMode::Simulate;
    for (PhysicsWheelItem& item : ring.items)
        item.enabled = item.enabled && (LiveInSimulate(item) || (test && OfTest(item)));
    return ring;
}

} // namespace

ui::Icon ShapeKindIcon(wem::PhysicsShapeKind kind) {
    switch (kind) {
    case wem::PhysicsShapeKind::Sphere:
        return ui::Icon::Sphere;
    case wem::PhysicsShapeKind::Box:
        return ui::Icon::PhysBox;
    case wem::PhysicsShapeKind::Cylinder:
        return ui::Icon::Cylinder;
    case wem::PhysicsShapeKind::ConvexHull:
        return ui::Icon::Hull;
    case wem::PhysicsShapeKind::TriangleMesh:
        return ui::Icon::TriMesh;
    default:
        return ui::Icon::Capsule;
    }
}

ui::Icon JointKindIcon(wem::JointKind kind) {
    switch (kind) {
    case wem::JointKind::Revolute:
        return ui::Icon::JointHinge;
    case wem::JointKind::Spherical:
        return ui::Icon::JointBall;
    case wem::JointKind::Weld:
        return ui::Icon::JointWeld;
    case wem::JointKind::Prismatic:
        return ui::Icon::JointSlider;
    case wem::JointKind::Distance:
        return ui::Icon::JointDistance;
    default:
        return ui::Icon::ConeTwist;
    }
}

ui::Icon ForceKindIcon(wem::ForceKind kind) {
    switch (kind) {
    case wem::ForceKind::Directional:
        return ui::Icon::ForceDirectional;
    case wem::ForceKind::Radial:
        return ui::Icon::ForceRadial;
    case wem::ForceKind::Drag:
        return ui::Icon::ForceDrag;
    default:
        return ui::Icon::ForceVortex;
    }
}

ui::Icon ForceVolumeIcon(wem::ForceVolume volume) {
    switch (volume) {
    case wem::ForceVolume::Sphere:
        return ui::Icon::Sphere;
    case wem::ForceVolume::Cylinder:
        return ui::Icon::Cylinder;
    case wem::ForceVolume::Box:
        return ui::Icon::PhysBox;
    case wem::ForceVolume::Hemisphere:
        return ui::Icon::Hemisphere;
    default:
        return ui::Icon::Cone;
    }
}

ui::Icon PhysicsModeIcon(PhysicsMode mode) {
    switch (mode) {
    case PhysicsMode::Cloth:
        return ui::Icon::Cloth;
    case PhysicsMode::Test:
        return ui::Icon::Play;
    case PhysicsMode::Simulate:
        return ui::Icon::Animation;
    default:
        return ui::Icon::Ragdoll;
    }
}

const char* PhysicsModeKey(PhysicsMode mode) {
    switch (mode) {
    case PhysicsMode::Cloth:
        return "physics.mode.cloth";
    case PhysicsMode::Test:
        return "physics.mode.test";
    case PhysicsMode::Simulate:
        return "physics.mode.simulate";
    default:
        return "physics.mode.rig";
    }
}

ui::Icon SetupKindIcon(SetupKind kind) {
    switch (kind) {
    case SetupKind::HingedPart:
        return ui::Icon::JointHinge;
    case SetupKind::HangingChain:
        return ui::Icon::BodyChain;
    case SetupKind::SwingingProp:
        return ui::Icon::JointBall;
    case SetupKind::WeldedProp:
        return ui::Icon::JointWeld;
    case SetupKind::Debris:
        return ui::Icon::Drop;
    default:
        return ui::Icon::PhysBox;
    }
}

PhysicsRing PhysicsRingOf(const PhysicsSelection& selection, bool playing, PhysicsMode mode) {
    if (playing)
        return PhysicsRing::Test;
    const PhysicsPick* primary = selection.Primary();
    if (mode == PhysicsMode::Cloth)
        return primary == nullptr                 ? PhysicsRing::ClothEmpty
               : primary->kind == Kind::Cloth    ? PhysicsRing::Cloth
               : primary->kind == Kind::Collider ? PhysicsRing::Collider
                                                 : PhysicsRing::ClothEmpty;
    if (primary == nullptr)
        return PhysicsRing::Empty;
    switch (primary->kind) {
    case Kind::Bone:
        return PhysicsRing::Bone;
    case Kind::Body:
    case Kind::Rig:
        return PhysicsRing::Body;
    case Kind::Joint:
        return PhysicsRing::Joint;
    case Kind::Force:
        return PhysicsRing::Force;
    default:
        return PhysicsRing::Empty;
    }
}

std::optional<std::vector<PhysicsPick>> SelectedBy(const wem::Model& model, const PhysicsSelection& selection,
                                                   u8 filter, PhysicsSelectVerb verb) {
    std::vector<PhysicsPick> out;
    const PhysicsPick* primary = selection.Primary();
    switch (verb) {
    case S::All:
        out = AllPicks(model, filter);
        break;
    case S::None:
        if (selection.Empty())
            return std::nullopt;
        return out;
    case S::Invert:
        for (const PhysicsPick& pick : AllPicks(model, filter))
            if (!selection.Contains(pick))
                out.push_back(pick);
        break;
    case S::AllBodies:
        out = AllPicks(model, kPickBodies);
        break;
    case S::AllJoints:
        out = AllPicks(model, kPickJoints);
        break;
    case S::Chain:
        for (const PhysicsPick& pick : selection.items)
            for (const PhysicsPick& link : ChainOf(model, pick))
                AddPicks(out, link);
        break;
    case S::Parent:
    case S::Child:
    case S::Previous:
    case S::Next: {
        constexpr PhysicsWalk kWalks[] = {PhysicsWalk::Parent, PhysicsWalk::Child, PhysicsWalk::Previous,
                                          PhysicsWalk::Next};
        if (const std::optional<PhysicsPick> to =
                WalkOf(model, selection, kWalks[static_cast<u32>(verb) - static_cast<u32>(S::Parent)]))
            out.push_back(*to);
        break;
    }
    case S::Holding:
    case S::Held:
    case S::Both:
        if (primary != nullptr && primary->kind == Kind::Joint)
            if (const wem::PhysicsJoint* joint = model.physics.joint(primary->id)) {
                if (verb != S::Held && model.physics.body(joint->bodyA) != nullptr)
                    out.push_back({Kind::Body, joint->bodyA});
                if (verb != S::Holding && model.physics.body(joint->bodyB) != nullptr)
                    out.push_back({Kind::Body, joint->bodyB});
            }
        break;
    case S::WithProblems:
    case S::Count:
        break;
    }
    if (out.empty())
        return std::nullopt;
    return out;
}

bool ApplyView(const wem::Model& model, const PhysicsSelection& selection, PhysicsViewVerb verb,
               PhysicsViewOptions& view) {
    switch (verb) {
    case PhysicsViewVerb::Hide: {
        bool changed = false;
        for (const u32 id : Resolve(model, selection, PhysicsNeed::Records).ids)
            if (std::find(view.hidden.begin(), view.hidden.end(), id) == view.hidden.end()) {
                view.hidden.push_back(id);
                changed = true;
            }
        return changed;
    }
    case PhysicsViewVerb::Isolate: {
        const std::vector<u32> keep = IsolateKeeps(model, selection);
        if (keep.empty())
            return false;
        view.hidden.clear();
        // Records only: a force field's pick is a node, which no record id names.
        for (const PhysicsPick& pick : AllPicks(model, kPickEverything))
            if (pick.kind != Kind::Force && std::find(keep.begin(), keep.end(), pick.id) == keep.end())
                view.hidden.push_back(pick.id);
        view.isolated = true;
        return true;
    }
    case PhysicsViewVerb::ShowAll: {
        const bool changed = !view.hidden.empty() || view.isolated;
        view.hidden.clear();
        view.isolated = false;
        return changed;
    }
    }
    return false;
}

PhysicsWheelRing BuildPhysicsRing(const PhysicsWheelState& state) {
    Ring r{state, {}};
    switch (state.ring) {
    case PhysicsRing::Empty:
        r.Opens(ui::Icon::Ragdoll, "physics.wheel.ragdoll", PhysicsSubmenu::Ragdoll);
        r.Opens(ui::Icon::Capsule, "physics.wheel.body", PhysicsSubmenu::Body);
        r.Opens(ui::Icon::ConeTwist, "physics.wheel.joint", PhysicsSubmenu::Joint);
        r.Opens(ui::Icon::Play, "physics.wheel.test", PhysicsSubmenu::Test);
        r.Shared();
        r.Add(ui::Icon::Extents, "physics.wheel.frame_all", PackPhysicsWheel(C::FrameAll));
        r.Add(ui::Icon::Ragdoll, "physics.wheel.open_setups", PackPhysicsWheel(C::OpenSetups));
        r.Opens(ui::Icon::ForceField, "physics.wheel.force", PhysicsSubmenu::Force);
        r.PlayRow();
        r.Add(ui::Icon::GoStart, "physics.reset", PackPhysicsWheel(C::Reset));
        break;
    case PhysicsRing::Bone:
        r.Verb(ShapeKindIcon(state.bodyKind), "physics.add_body", PackPhysicsWheel(C::AddBody), state.bones,
               state.addBody);
        r.Opens(ui::Icon::Capsule, "physics.wheel.body_as", PhysicsSubmenu::BodyAs, state.addBody == nullptr);
        r.Verb(ui::Icon::Link, "physics.create.join", PackPhysicsWheel(C::Join), state.bones);
        r.Opens(ui::Icon::Ragdoll, "physics.wheel.ragdoll", PhysicsSubmenu::RagdollPoints);
        r.Shared();
        r.Add(ui::Icon::Extents, "edit.wheel.frame", PackPhysicsWheel(C::Frame));
        r.Opens(ui::Icon::Ragdoll, "physics.create.setups", PhysicsSubmenu::Setups);
        r.Verb(ui::Icon::Mirror, "physics.menu.mirror", PackPhysicsWheel(C::Mirror), state.records);
        r.Verb(ui::Icon::Delete, "physics.wheel.remove_here", PackPhysicsWheel(C::Delete), state.records);
        break;
    case PhysicsRing::Body:
        r.Opens(ui::Icon::Auto, "physics.fit", PhysicsSubmenu::Fit, state.bodies.applied != 0);
        r.Opens(ShapeKindIcon(state.shapeKind), "physics.inspector.shapes", PhysicsSubmenu::Shape, state.shapes != 0);
        r.Opens(ui::Icon::Physics, "physics.menu.state", PhysicsSubmenu::State, state.bodies.applied != 0);
        r.Opens(ui::Icon::Envelope, "physics.menu.material", PhysicsSubmenu::Material, state.bodies.applied != 0);
        r.Shared();
        r.Verb(ui::Icon::Mirror, "physics.menu.mirror", PackPhysicsWheel(C::Mirror), state.records);
        r.Verb(ui::Icon::Link, "physics.create.join", PackPhysicsWheel(C::Join), state.bodies);
        r.Verb(ui::Icon::Physics, "physics.wheel.balance", PackPhysicsWheel(C::Balance), state.bodies);
        r.Verb(ui::Icon::Auto, "physics.wheel.clear_overlaps", PackPhysicsWheel(C::ClearOverlaps), state.bodies);
        r.Verb(ui::Icon::Padlock, state.locked ? "physics.menu.unlock" : "physics.menu.lock",
               PackPhysicsWheel(C::Lock, state.locked ? 0u : 1u), state.records);
        r.Verb(ui::Icon::Delete, "physics.menu.delete", PackPhysicsWheel(C::Delete), state.records);
        r.Add(ui::Icon::Extents, "edit.wheel.frame", PackPhysicsWheel(C::Frame));
        break;
    case PhysicsRing::Joint: {
        r.Opens(JointKindIcon(state.kind), "physics.menu.kind", PhysicsSubmenu::Kind, state.joints.applied != 0);
        r.Opens(ui::Icon::ConeTwist, "physics.inspector.range", PhysicsSubmenu::Range, state.joints.applied != 0);
        r.Opens(ui::Icon::Rotate, "physics.inspector.pivot_axes", PhysicsSubmenu::PivotAxes,
                state.joints.applied != 0);
        PhysicsWheelItem& collide =
            r.Toggle(ui::Icon::Link, "physics.create.collide", PackPhysicsWheel(C::Collide, state.collide ? 0u : 1u),
                     state.collide);
        collide.enabled = state.joints.applied != 0;
        r.Shared();
        r.Verb(ui::Icon::Mirror, "physics.menu.mirror", PackPhysicsWheel(C::Mirror), state.records);
        r.Verb(ui::Icon::Padlock, state.locked ? "physics.menu.unlock" : "physics.menu.lock",
               PackPhysicsWheel(C::Lock, state.locked ? 0u : 1u), state.records);
        r.Verb(ui::Icon::Delete, "physics.menu.delete", PackPhysicsWheel(C::Delete), state.records);
        r.Add(ui::Icon::Extents, "edit.wheel.frame", PackPhysicsWheel(C::Frame));
        break;
    }
    case PhysicsRing::Test:
        r.Add(ui::Icon::Pause, "physics.pause", PackPhysicsWheel(C::Play));
        r.Opens(ui::Icon::Sequences, "physics.test.start", PhysicsSubmenu::TestStart);
        r.Add(ui::Icon::GoStart, "physics.reset", PackPhysicsWheel(C::Reset));
        r.Opens(ui::Icon::Drop, "physics.test.drop", PhysicsSubmenu::TestDrop);
        r.Shared();
        r.SpeedRows();
        r.Toggle(ui::Icon::Extents, "physics.test.floor", PackPhysicsWheel(C::TestFloor), state.test.floor);
        r.Opens(ui::Icon::Wind, "physics.test.world", PhysicsSubmenu::TestWorld);
        r.Add(ui::Icon::Blast, "physics.test.blast_now", PackPhysicsWheel(C::Blast));
        r.Add(ui::Icon::Extents, "physics.wheel.frame_all", PackPhysicsWheel(C::FrameAll));
        // What is let go, and whether a looping clip loops
        // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §7.2).
        r.Opens(ui::Icon::Ragdoll, "physics.test.ragdolls", PhysicsSubmenu::TestRagdolls);
        r.Toggle(ui::Icon::Restart, "physics.test.loop", PackPhysicsWheel(C::TestLoop), state.test.loop);
        break;
    case PhysicsRing::Cloth: {
        // A cloth's: Faces… first, Feel, Hang and its colliders, then Remake
        // and Delete (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §9).
        const char* noRecipe = state.clothRecipe ? nullptr : "physics.cloth.why.imported";
        PhysicsWheelItem& faces = r.Add(ui::Icon::PickFace, "physics.cloth.faces", PackPhysicsWheel(C::ClothFaces),
                                        noRecipe == nullptr);
        if (noRecipe != nullptr)
            faces.note = r.T(noRecipe);
        r.Opens(ui::Icon::Cloth, "physics.cloth.step.feel", PhysicsSubmenu::ClothFeel);
        r.Opens(ui::Icon::Pin, "physics.cloth.step.hang", PhysicsSubmenu::ClothHang);
        r.Opens(ui::Icon::Envelope, "physics.cloth.list.colliders", PhysicsSubmenu::ClothColliders);
        r.Shared();
        PhysicsWheelItem& remake =
            r.Add(ui::Icon::Restart, "physics.cloth.remake", PackPhysicsWheel(C::ClothRemake), noRecipe == nullptr);
        if (noRecipe != nullptr)
            remake.note = r.T(noRecipe);
        r.Add(ui::Icon::Delete, "physics.cloth.delete", PackPhysicsWheel(C::ClothDelete));
        r.Add(ui::Icon::Extents, "edit.wheel.frame", PackPhysicsWheel(C::Frame));
        break;
    }
    case PhysicsRing::Collider:
        r.Opens(ui::Icon::Cloth, "physics.cloth.used_by", PhysicsSubmenu::UsedBy);
        r.Add(ui::Icon::Delete, "physics.menu.delete", PackPhysicsWheel(C::Delete));
        r.Add(ui::Icon::Extents, "edit.wheel.frame", PackPhysicsWheel(C::Frame));
        r.Opens(ui::Icon::Envelope, "physics.cloth.list.colliders", PhysicsSubmenu::ClothColliders);
        r.Shared();
        break;
    case PhysicsRing::ClothEmpty:
        r.Add(ui::Icon::Cloth, "physics.cloth.new", PackPhysicsWheel(C::NewCloth));
        r.Opens(ui::Icon::PickFace, "ribbon.group.physics_choose", PhysicsSubmenu::ClothChoose);
        r.Opens(ui::Icon::Envelope, "physics.cloth.list.colliders", PhysicsSubmenu::ClothColliders);
        r.Opens(ui::Icon::Play, "physics.wheel.test", PhysicsSubmenu::Test);
        r.Shared();
        r.Add(ui::Icon::Extents, "physics.wheel.frame_all", PackPhysicsWheel(C::FrameAll));
        r.PlayRow();
        r.Add(ui::Icon::GoStart, "physics.reset", PackPhysicsWheel(C::Reset));
        break;
    case PhysicsRing::Force:
        r.Opens(ForceKindIcon(state.fieldKind), "physics.menu.force_kind", PhysicsSubmenu::ForceKind);
        r.Opens(ForceVolumeIcon(state.fieldVolume), "physics.force.volume", PhysicsSubmenu::ForceVolume);
        r.Add(ui::Icon::Delete, "physics.menu.delete", PackPhysicsWheel(C::Delete));
        r.Add(ui::Icon::Extents, "edit.wheel.frame", PackPhysicsWheel(C::Frame));
        r.Shared();
        r.Opens(ui::Icon::ForceField, "physics.wheel.force", PhysicsSubmenu::Force);
        r.Opens(ui::Icon::Wind, "physics.test.world", PhysicsSubmenu::TestWorld);
        r.PlayRow();
        break;
    }
    // With a tool lit a right click opens the wheel, not puts the tool down
    // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.2): this row does.
    if (state.toolLit)
        r.Add(ui::Icon::Cross, "physics.wheel.tool_down", PackPhysicsWheel(C::ToolDown));
    return InMode(std::move(r.out), state);
}

PhysicsWheelRing BuildPhysicsSubmenu(PhysicsSubmenu submenu, const PhysicsWheelState& state) {
    Ring r{state, {}};
    switch (submenu) {
    case PhysicsSubmenu::ClothFeel: {
        const std::span<const wem::ClothPreset> presets = wem::Sc2ClothPresets();
        for (u32 i = 0; i < presets.size(); ++i) {
            const std::string key = "physics.cloth.preset." + std::string(presets[i].name);
            r.Add(ui::Icon::Cloth, key.c_str(), PackPhysicsWheel(C::ClothPreset, i)).check =
                state.clothPreset == i ? WheelCheck::On : WheelCheck::Off;
        }
        r.EndSectors();
        break;
    }
    case PhysicsSubmenu::ClothHang: {
        r.Toggle(ui::Icon::Pin, "physics.pin_brush", PackPhysicsWheel(C::Brush, 1), state.brush == 1);
        r.Toggle(ui::Icon::Unlocked, "physics.free_brush", PackPhysicsWheel(C::Brush, 0), state.brush == 2);
        const char* why = !state.clothRecipe  ? "physics.cloth.why.imported"
                          : !state.pinsPainted ? "physics.cloth.pins_by_rule.none"
                                               : nullptr;
        PhysicsWheelItem& rule =
            r.Add(ui::Icon::Restart, "physics.cloth.pins_by_rule", PackPhysicsWheel(C::PinsByRule), why == nullptr);
        if (why != nullptr)
            rule.note = r.T(why);
        r.EndSectors();
        break;
    }
    case PhysicsSubmenu::ClothColliders: {
        r.Toggle(ui::Icon::Envelope, "physics.cloth.fit_on_click", PackPhysicsWheel(C::FitOnClick), state.fitOnClick)
            .sticky = false;
        r.Toggle(ui::Icon::Capsule, "physics.cloth.from_bodies", PackPhysicsWheel(C::FromBodies), state.fromBodies)
            .sticky = false;
        static constexpr std::pair<ColliderShape, ui::Icon> kShapes[] = {{ColliderShape::Capsule, ui::Icon::Capsule},
                                                                         {ColliderShape::Sphere, ui::Icon::Sphere},
                                                                         {ColliderShape::Plane, ui::Icon::MakePlanar}};
        for (const auto& [shape, icon] : kShapes) {
            if (shape == ColliderShape::Plane && !state.offers.planeColliders)
                continue;
            PhysicsWheelItem& item = r.Add(icon, ColliderShapeKey(shape),
                                           PackPhysicsWheel(C::DrawCollider, static_cast<u32>(shape)));
            item.check = state.drawing == shape ? WheelCheck::On : WheelCheck::Off;
        }
        r.EndSectors();
        break;
    }
    case PhysicsSubmenu::ClothChoose: {
        r.Toggle(ui::Icon::ByBone, "physics.cloth.by_bone", PackPhysicsWheel(C::ChooseWay, 0), state.byBone);
        r.Toggle(ui::Icon::RegionBrush, "physics.cloth.brush", PackPhysicsWheel(C::ChooseWay, 1), state.faceBrush);
        r.Toggle(ui::Icon::Through, "edit.mesh.select.through", PackPhysicsWheel(C::ChooseWay, 2), state.through);
        r.Add(ui::Icon::Islands, "edit.mesh.select.linked",
              PackPhysicsWheel(C::ChooseCommand, static_cast<u32>(ElementCommand::Linked)));
        r.Add(ui::Icon::Grow, "physics.cloth.grow",
              PackPhysicsWheel(C::ChooseCommand, static_cast<u32>(ElementCommand::Grow)));
        r.Add(ui::Icon::Shrink, "physics.cloth.shrink",
              PackPhysicsWheel(C::ChooseCommand, static_cast<u32>(ElementCommand::Shrink)));
        r.Add(ui::Icon::SelectNone, "physics.cloth.clear",
              PackPhysicsWheel(C::ChooseCommand, static_cast<u32>(ElementCommand::None)));
        r.EndSectors();
        break;
    }
    case PhysicsSubmenu::TestRagdolls: {
        static constexpr const char* kKeys[] = {"physics.test.ragdolls.let_go", "physics.test.ragdolls.as_animated",
                                                "physics.test.ragdolls.whole_model"};
        using Ragdolls = PhysicsTestOptions::Ragdolls;
        // Saved under Warcraft III, The whole model reads as Let go.
        const Ragdolls shown =
            !state.wholeModel && state.test.ragdolls == Ragdolls::WholeModel ? Ragdolls::LetGo : state.test.ragdolls;
        for (u32 k = 0; k < static_cast<u32>(Ragdolls::Count); ++k) {
            if (static_cast<Ragdolls>(k) == Ragdolls::WholeModel && !state.wholeModel)
                continue;
            r.Add(ui::Icon::Ragdoll, kKeys[k], PackPhysicsWheel(C::TestRagdolls, k)).check =
                shown == static_cast<Ragdolls>(k) ? WheelCheck::On : WheelCheck::Off;
        }
        r.EndSectors();
        break;
    }
    case PhysicsSubmenu::UsedBy:
        for (const PhysicsWheelState::ClothRow& row : state.cloths) {
            PhysicsWheelItem& item = r.Toggle(ui::Icon::Cloth, "physics.cloth.used_by",
                                              PackPhysicsWheel(C::UsedBy, row.id), row.uses);
            item.label = row.name;
        }
        // A collider no cloth could use still says so.
        if (state.cloths.empty())
            r.Add(ui::Icon::None, "physics.cloth.list.none", 0, false);
        r.EndSectors();
        break;
    case PhysicsSubmenu::Pick: {
        struct Row {
            u8 filter;
            ui::Icon icon;
            const char* key;
        };
        static constexpr Row kRows[] = {
            {kPickBones, ui::Icon::PickBones, "physics.pick.bones"},
            {kPickBodies, ui::Icon::PickBodies, "physics.pick.bodies"},
            {kPickJoints, ui::Icon::PickJoints, "physics.pick.joints"},
            {kPickEverything, ui::Icon::SelectAll, "physics.pick.everything"},
        };
        for (const Row& row : kRows)
            r.Add(row.icon, row.key, PackPhysicsWheel(C::Filter, row.filter)).check =
                state.filter == row.filter ? WheelCheck::On : WheelCheck::Off;
        r.EndSectors();
        break;
    }
    case PhysicsSubmenu::Select:
        switch (state.ring) {
        case PhysicsRing::Bone:
            r.Select(ui::Icon::BodyChain, "physics.select.chain", S::Chain);
            r.Select(ui::Icon::Pointer, "physics.select.parent", S::Parent);
            r.Select(ui::Icon::Pointer, "physics.select.child", S::Child);
            break;
        case PhysicsRing::Body:
            r.Select(ui::Icon::BodyChain, "physics.select.chain", S::Chain);
            r.Select(ui::Icon::Pointer, "physics.select.parent", S::Parent);
            r.Select(ui::Icon::Pointer, "physics.select.child", S::Child);
            r.Select(ui::Icon::Pointer, "physics.select.previous", S::Previous);
            r.Select(ui::Icon::Pointer, "physics.select.next", S::Next);
            break;
        case PhysicsRing::Joint:
            r.Select(ui::Icon::PickBodies, "physics.select.holding", S::Holding);
            r.Select(ui::Icon::PickBodies, "physics.select.held", S::Held);
            r.Select(ui::Icon::PickBodies, "physics.select.both", S::Both);
            r.Select(ui::Icon::PickJoints, "physics.select.joint_above", S::Parent);
            r.Select(ui::Icon::PickJoints, "physics.select.joint_below", S::Child);
            break;
        default:
            r.Select(ui::Icon::PickBodies, "physics.select.all_bodies", S::AllBodies);
            r.Select(ui::Icon::PickJoints, "physics.select.all_joints", S::AllJoints);
            r.Select(ui::Icon::Hidden, "physics.select.with_problems", S::WithProblems);
            break;
        }
        r.EndSectors();
        r.Select(ui::Icon::SelectAll, "edit.select_all", S::All);
        if (state.ring != PhysicsRing::Empty && state.ring != PhysicsRing::Test) {
            r.Select(ui::Icon::SelectNone, "edit.select_none", S::None);
            r.Select(ui::Icon::SelectInvert, "edit.select_invert", S::Invert);
        }
        break;
    case PhysicsSubmenu::View:
        r.Verb(ui::Icon::Hidden, "edit.wheel.hide", PackPhysicsWheel(C::View, static_cast<u32>(PhysicsViewVerb::Hide)),
               state.records);
        r.Verb(ui::Icon::Cube, "edit.wheel.isolate",
               PackPhysicsWheel(C::View, static_cast<u32>(PhysicsViewVerb::Isolate)), state.records);
        r.Add(ui::Icon::Visible, "edit.wheel.unhide_all",
              PackPhysicsWheel(C::View, static_cast<u32>(PhysicsViewVerb::ShowAll)), state.anyHidden);
        r.Add(ui::Icon::Extents, "edit.wheel.frame", PackPhysicsWheel(C::Frame));
        r.EndSectors();
        r.Toggle(ui::Icon::Link, "physics.show_joints", PackPhysicsWheel(C::ShowJoints), state.showJoints);
        r.Toggle(ui::Icon::Cloth, "physics.show_cloth", PackPhysicsWheel(C::ShowCloth), state.showCloth);
        r.Toggle(ui::Icon::PickPoint, "physics.show_drivers", PackPhysicsWheel(C::ShowDrivers), state.showDrivers);
        r.Toggle(ui::Icon::Mirror, "physics.symmetric", PackPhysicsWheel(C::Symmetric), state.symmetric);
        // The four modes, the lit one the mode: a row here, as a ring opened
        // from a ring's ring would not open.
        for (u32 m = 0; m < static_cast<u32>(PhysicsMode::Count); ++m) {
            const auto mode = static_cast<PhysicsMode>(m);
            r.Toggle(PhysicsModeIcon(mode), PhysicsModeKey(mode), PackPhysicsWheel(C::Mode, m), state.mode == mode)
                .sticky = false;
        }
        break;
    case PhysicsSubmenu::Ragdoll:
    case PhysicsSubmenu::RagdollPoints: {
        const auto command = [&](ui::Icon icon, const char* key, RagdollCommand verb, const char* refusal) {
            PhysicsWheelItem& item =
                r.Add(icon, key, PackPhysicsWheel(C::Ragdoll, static_cast<u32>(verb)), refusal == nullptr);
            if (refusal != nullptr)
                item.note = r.T(refusal);
        };
        const char* none = state.hasRagdoll ? nullptr : "physics.refused.no_ragdoll";
        const char* noBones = state.bones.applied != 0 ? nullptr : "physics.refused.no_nodes";
        if (submenu == PhysicsSubmenu::Ragdoll) {
            command(ui::Icon::PickBones, "physics.ragdoll.select_figure", RagdollCommand::SelectFigure, state.ragdoll);
            command(ui::Icon::Ragdoll, "physics.wheel.from_figure", RagdollCommand::FromFigure, state.ragdoll);
            command(ui::Icon::Auto, "physics.wheel.refit_all", RagdollCommand::RefitAll, none);
            command(ui::Icon::Physics, "physics.wheel.new_ragdoll", RagdollCommand::New,
                    state.bones.applied != 0 ? nullptr : state.ragdoll);
        } else {
            command(ui::Icon::Ragdoll, "physics.wheel.add_to", RagdollCommand::Add, none ? none : noBones);
            command(ui::Icon::Delete, "physics.wheel.remove_from", RagdollCommand::Remove, none ? none : noBones);
            command(ui::Icon::PickBones, "physics.wheel.from_these", RagdollCommand::FromPicks, noBones);
        }
        r.EndSectors();
        break;
    }
    case PhysicsSubmenu::Body:
    case PhysicsSubmenu::BodyAs:
        for (const wem::PhysicsShapeKind kind : kCreateBodyKinds) {
            const bool arm = submenu == PhysicsSubmenu::Body;
            PhysicsWheelItem& item =
                arm ? r.Add(ShapeKindIcon(kind), ShapeKindKey(kind),
                            PackPhysicsWheel(C::ArmBody, static_cast<u32>(kind)))
                    : r.Verb(ShapeKindIcon(kind), ShapeKindKey(kind),
                             PackPhysicsWheel(C::AddBodyAs, static_cast<u32>(kind)), state.bones, state.addBody);
            item.check = state.bodyKind == kind ? WheelCheck::On : WheelCheck::Off;
        }
        r.EndSectors();
        break;
    case PhysicsSubmenu::Joint:
    case PhysicsSubmenu::Kind:
        for (const wem::JointKind kind : kCreateJointKinds) {
            if (!state.offers.Joint(kind))
                continue;
            const bool arm = submenu == PhysicsSubmenu::Joint;
            PhysicsWheelItem& item =
                arm ? r.Add(JointKindIcon(kind), JointKindKey(kind),
                            PackPhysicsWheel(C::ArmJoin, static_cast<u32>(kind)))
                    : r.Verb(JointKindIcon(kind), JointKindKey(kind),
                             PackPhysicsWheel(C::Retype, static_cast<u32>(kind)), state.joints);
            item.check = (arm ? state.jointKind : state.kind) == kind ? WheelCheck::On : WheelCheck::Off;
        }
        r.EndSectors();
        break;
    case PhysicsSubmenu::Test:
        r.PlayRow();
        r.Opens(ui::Icon::Sequences, "physics.test.start", PhysicsSubmenu::TestStart);
        r.Add(ui::Icon::GoStart, "physics.reset", PackPhysicsWheel(C::Reset));
        r.Opens(ui::Icon::Drop, "physics.test.drop", PhysicsSubmenu::TestDrop);
        r.EndSectors();
        r.SpeedRows();
        r.Toggle(ui::Icon::Extents, "physics.test.floor", PackPhysicsWheel(C::TestFloor), state.test.floor);
        r.Opens(ui::Icon::Wind, "physics.test.world", PhysicsSubmenu::TestWorld);
        break;
    case PhysicsSubmenu::Force:
    case PhysicsSubmenu::ForceKind:
        for (const wem::ForceKind kind : kCreateForceKinds) {
            const bool arm = submenu == PhysicsSubmenu::Force;
            PhysicsWheelItem& item = r.Add(ForceKindIcon(kind), ForceKindKey(kind),
                                           PackPhysicsWheel(arm ? C::ArmForce : C::SetForceKind, static_cast<u32>(kind)));
            item.check = (arm ? state.forceKind : state.fieldKind) == kind ? WheelCheck::On : WheelCheck::Off;
        }
        r.EndSectors();
        // What the next field is drawn as.
        if (submenu == PhysicsSubmenu::Force)
            for (const wem::ForceVolume volume : kCreateForceVolumes)
                r.Add(ForceVolumeIcon(volume), ForceVolumeKey(volume),
                      PackPhysicsWheel(C::ForceVolume, static_cast<u32>(volume)))
                    .check = state.forceVolume == volume ? WheelCheck::On : WheelCheck::Off;
        break;
    case PhysicsSubmenu::ForceVolume:
        for (const wem::ForceVolume volume : kCreateForceVolumes)
            r.Add(ForceVolumeIcon(volume), ForceVolumeKey(volume),
                  PackPhysicsWheel(C::SetForceVolume, static_cast<u32>(volume)))
                .check = state.fieldVolume == volume ? WheelCheck::On : WheelCheck::Off;
        r.EndSectors();
        break;
    case PhysicsSubmenu::TestWorld:
        r.Toggle(ui::Icon::Wind, "physics.test.wind", PackPhysicsWheel(C::Wind), state.test.wind);
        r.Add(ui::Icon::Blast, "physics.test.blast_now", PackPhysicsWheel(C::Blast));
        r.Toggle(ui::Icon::Blast, "physics.test.blast_at_start", PackPhysicsWheel(C::BlastAtStart),
                 state.test.blastAtStart);
        r.EndSectors();
        break;
    case PhysicsSubmenu::TestStart: {
        using Start = PhysicsTestOptions::Start;
        const auto start = [&](const char* key, Start which) {
            PhysicsWheelItem& item = r.Add(ui::Icon::Sequences, key, PackPhysicsWheel(C::TestStart, static_cast<u32>(which)));
            item.check = state.test.start == which ? WheelCheck::On : WheelCheck::Off;
        };
        start("physics.test.from_rest", Start::Rest);
        start("physics.test.from_death", Start::DeathClip);
        r.EndSectors();
        // Any clip, from its start.
        for (const auto& [index, name] : state.clips) {
            PhysicsWheelItem& item = r.Add(ui::Icon::Sequences, "", PackPhysicsWheel(C::TestClip, index));
            item.label = name;
            item.check = state.test.start == Start::Clip && state.test.clip == index ? WheelCheck::On : WheelCheck::Off;
        }
        break;
    }
    case PhysicsSubmenu::TestDrop: {
        static constexpr u32 kHeights[] = {0, 25, 50, 100};
        static constexpr const char* kKeys[] = {"physics.test.drop_0", "physics.test.drop_25", "physics.test.drop_50",
                                                "physics.test.drop_100"};
        for (u32 h = 0; h < 4; ++h) {
            PhysicsWheelItem& item = r.Add(ui::Icon::Drop, kKeys[h], PackPhysicsWheel(C::TestDrop, kHeights[h]));
            item.check = state.test.drop == static_cast<f32>(kHeights[h]) ? WheelCheck::On : WheelCheck::Off;
            // The height in the document's units (a drop is stated in Warcraft III's).
            if (h > 0) {
                char height[32];
                std::snprintf(height, sizeof height, "%g", static_cast<double>(kHeights[h] * state.unit));
                char label[128];
                std::snprintf(label, sizeof label, r.T(kKeys[h]), height);
                item.label = label;
            }
        }
        r.EndSectors();
        r.Toggle(ui::Icon::Tilt, "physics.test.random_tilt", PackPhysicsWheel(C::TestRandomTilt), state.test.randomTilt);
        break;
    }
    case PhysicsSubmenu::State:
        for (const BodyState body : {BodyState::Dynamic, BodyState::Follows, BodyState::Static, BodyState::Inherit})
            r.Verb(ui::Icon::Physics, BodyStateKey(body), PackPhysicsWheel(C::SetState, static_cast<u32>(body)),
                   state.bodies)
                .check = state.state == body ? WheelCheck::On : WheelCheck::Off;
        r.EndSectors();
        break;
    case PhysicsSubmenu::Material: {
        // Twenty-two presets are rows, never sectors.
        r.EndSectors();
        for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials()) {
            const std::string key = MaterialKey(preset.id);
            r.Verb(ui::Icon::Envelope, key.c_str(), PackPhysicsWheel(C::SetMaterial, preset.id), state.bodies)
                .check = state.material == preset.id ? WheelCheck::On : WheelCheck::Off;
        }
        break;
    }
    case PhysicsSubmenu::Setups:
        for (u32 k = 0; k < static_cast<u32>(SetupKind::Count); ++k) {
            const auto kind = static_cast<SetupKind>(k);
            r.Verb(SetupKindIcon(kind), SetupKindKey(kind), PackPhysicsWheel(C::Setup, k), state.bones);
        }
        r.EndSectors();
        // A rig from each Ragdoll pose stage (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §12).
        for (const PhysicsWheelState::StageRow& stage : state.stages) {
            char label[160];
            std::snprintf(label, sizeof label, r.T("physics.setups.from_stage"), stage.name.c_str());
            PhysicsWheelItem& item = r.Add(ui::Icon::Sequences, "", PackPhysicsWheel(C::RigFromStage, stage.index),
                                           stage.refusal == nullptr);
            item.label = label;
            if (stage.refusal != nullptr)
                item.note = r.T(stage.refusal);
        }
        break;
    case PhysicsSubmenu::Shape: {
        // Change to: the kind it is checked and left alone.
        for (const wem::PhysicsShapeKind kind : kCreateBodyKinds) {
            PhysicsWheelItem& item = r.Add(ShapeKindIcon(kind), ShapeKindKey(kind),
                                           PackPhysicsWheel(C::ChangeShape, static_cast<u32>(kind)),
                                           kind != state.shapeKind);
            item.check = kind == state.shapeKind ? WheelCheck::On : WheelCheck::Off;
        }
        r.EndSectors();
        r.Add(ShapeKindIcon(state.bodyKind), "physics.wheel.add_shape", PackPhysicsWheel(C::AddShape));
        PhysicsWheelItem& remove =
            r.Add(ui::Icon::Delete, "physics.inspector.remove_shape", PackPhysicsWheel(C::RemoveShape), state.shapes > 1);
        if (state.shapes < 2)
            remove.note = r.T("physics.refused.last_shape");
        break;
    }
    case PhysicsSubmenu::Range: {
        static constexpr const char* kPresets[] = {"physics.range.stiff", "physics.range.normal", "physics.range.loose",
                                                   "physics.range.free", "physics.range.by_role"};
        for (u32 p = 0; p < static_cast<u32>(RangePreset::Count); ++p)
            r.Verb(ui::Icon::ConeTwist, kPresets[p], PackPhysicsWheel(C::Range, p), state.joints);
        r.Verb(ui::Icon::Sequences, "physics.wheel.from_animation", PackPhysicsWheel(C::FromAnimation), state.joints);
        r.EndSectors();
        break;
    }
    case PhysicsSubmenu::PivotAxes: {
        using Op = JointFrameOp;
        struct Row {
            Op op;
            ui::Icon icon;
            const char* key;
        };
        static constexpr Row kSectors[] = {
            {Op::PivotOnChild, ui::Icon::PickJoints, "physics.pivot.child"},
            {Op::PivotOnParent, ui::Icon::PickJoints, "physics.pivot.parent"},
            {Op::PivotAtContact, ui::Icon::PickJoints, "physics.pivot.contact"},
            {Op::AxisAlongBone, ui::Icon::Rotate, "physics.axis.along"},
            {Op::AxisAcrossBend, ui::Icon::JointHinge, "physics.axis.across"},
            {Op::AxisOfHolder, ui::Icon::Rotate, "physics.axis.holder"},
            {Op::AxisOfHeld, ui::Icon::Rotate, "physics.axis.held"},
            {Op::ResetToRig, ui::Icon::GoStart, "physics.axis.reset"},
        };
        static constexpr Row kRows[] = {
            {Op::TurnAboutBone, ui::Icon::Rotate, "physics.axis.turn_bone"},
            {Op::TurnAboutUp, ui::Icon::Rotate, "physics.axis.turn_up"},
            {Op::Flip, ui::Icon::Mirror, "physics.axis.flip"},
        };
        const auto add = [&](const Row& row) {
            r.Verb(row.icon, row.key, PackPhysicsWheel(C::Reframe, static_cast<u32>(row.op)), state.joints,
                   state.reframe[static_cast<usize>(row.op)]);
        };
        for (const Row& row : kSectors)
            add(row);
        r.EndSectors();
        for (const Row& row : kRows)
            add(row);
        break;
    }
    case PhysicsSubmenu::Fit:
        r.Verb(ui::Icon::BonesHere, "physics.fit.to_bones", PackPhysicsWheel(C::FitBones), state.bodies);
        r.Verb(ui::Icon::Auto, "physics.fit.to_skin", PackPhysicsWheel(C::Fit), state.bodies);
        r.Verb(ui::Icon::PickMesh, "physics.fit.to_mesh", PackPhysicsWheel(C::FitMesh), state.bodies,
               state.meshPicks ? nullptr : "physics.refused.no_mesh_picks");
        r.Verb(ui::Icon::PickBones, "physics.fit.to_bone", PackPhysicsWheel(C::FitBoneLength), state.bodies);
        r.Verb(ui::Icon::Grow, "physics.fit.grow", PackPhysicsWheel(C::Scale, 1), state.bodies);
        r.Verb(ui::Icon::Shrink, "physics.fit.shrink", PackPhysicsWheel(C::Scale, 0), state.bodies);
        // Clear overlaps is Tune's own and the body ring's (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §12).
        r.EndSectors();
        break;
    case PhysicsSubmenu::None:
    case PhysicsSubmenu::Count:
        break;
    }
    return InMode(std::move(r.out), state);
}

} // namespace whiteout::flakes::edit
