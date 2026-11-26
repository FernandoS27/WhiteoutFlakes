#include "edit/physics_modes.h"

#include "edit/physics_edits.h"

namespace whiteout::flakes::edit {

ModeChange ModeChangeOf(PhysicsMode from, PhysicsMode to) {
    ModeChange change;
    if (from == to)
        return change;
    change.endRun = from == PhysicsMode::Simulate || to == PhysicsMode::Simulate;
    change.intoSimulate = to == PhysicsMode::Simulate;
    change.toolDown = from == PhysicsMode::Rig;
    change.clothDown = from == PhysicsMode::Cloth;
    change.pickCloth = to == PhysicsMode::Cloth;
    return change;
}

ClothStep StepOnEntry(const wem::Model& model, const wem::Cloth* cloth, std::optional<ClothStep> last) {
    if (model.physics.cloths.empty())
        return ClothStep::Faces;
    if (cloth != nullptr && !cloth->recipe)
        return ClothStep::Feel;
    return last.value_or(ClothStep::Feel);
}

bool PassesIn(PhysicsMode mode, u8 filter, PhysicsPick::Kind kind) {
    if (mode == PhysicsMode::Cloth && (kind == PhysicsPick::Kind::Cloth || kind == PhysicsPick::Kind::Collider))
        return true;
    return Passes(filter, kind);
}

std::optional<PhysicsPick> ClothPickOnEntry(const wem::Model& model, const PhysicsSelection& picks) {
    using Kind = PhysicsPick::Kind;
    for (const PhysicsPick& pick : picks.items)
        if (pick.kind == Kind::Cloth || pick.kind == Kind::Collider)
            return std::nullopt;
    if (model.physics.cloths.size() != 1)
        return std::nullopt;
    return PhysicsPick{Kind::Cloth, model.physics.cloths.front().id};
}

u32 ClothFacesOnOpen(const wem::Model& model, const PhysicsSelection& picks) {
    const PhysicsPick* primary = picks.Primary();
    const wem::Cloth* cloth =
        primary != nullptr && primary->kind == PhysicsPick::Kind::Cloth ? model.physics.cloth(primary->id) : nullptr;
    return cloth != nullptr && cloth->recipe ? cloth->id : 0;
}

void ArmClothClick(PhysicsViewOptions& view, ClothClick what) {
    using Brush = PhysicsViewOptions::Brush;
    view.brush = what == ClothClick::PinBrush ? Brush::Pin : what == ClothClick::FreeBrush ? Brush::Free : Brush::None;
    view.fitOnClick = what == ClothClick::FitOnClick;
    view.fromBodies = what == ClothClick::FromBodies;
}

} // namespace whiteout::flakes::edit
