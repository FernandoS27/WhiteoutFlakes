#include "edit/physics_click.h"

namespace whiteout::flakes::edit {

namespace {

using Kind = PhysicsPick::Kind;

/// The click's answer, before a drag is considered.
ToolClick Clicked(const ToolClickHits& hits, PhysicsTool tool, bool modified) {
    ToolClick click;
    const auto pick = [&](const PhysicsPick& what) {
        click.kind = ToolClickKind::Pick;
        click.pick = what;
        return click;
    };
    const auto make = [&](u32 bone) {
        click.kind = ToolClickKind::Make;
        click.bone = bone;
        click.pick = {Kind::Bone, bone};
        return click;
    };
    if (tool == PhysicsTool::Joint) {
        // A joint's marker picks; a body, a bone or the skin names an end.
        if (hits.record && hits.record->kind == Kind::Joint)
            return pick(*hits.record);
        std::optional<PhysicsPick> end;
        if (hits.bareBone != wem::kInvalidNode)
            end = PhysicsPick{Kind::Bone, hits.bareBone};
        else if (hits.record && hits.record->kind == Kind::Body)
            end = hits.record;
        else if (hits.skinBone != wem::kInvalidNode)
            end = hits.skinBody != 0 ? PhysicsPick{Kind::Body, hits.skinBody} : PhysicsPick{Kind::Bone, hits.skinBone};
        if (!end)
            return click;
        if (modified)
            return pick(*end);
        click.kind = ToolClickKind::Make;
        click.pick = *end;
        click.bone = end->kind == Kind::Bone ? end->id : wem::kInvalidNode;
        return click;
    }
    if (tool == PhysicsTool::Field) {
        // A field or a joint's marker picks; any other place is the field's.
        if (hits.record && hits.record->kind != Kind::Body)
            return pick(*hits.record);
        const u32 bone = hits.bareBone != wem::kInvalidNode     ? hits.bareBone
                         : hits.recordBone != wem::kInvalidNode ? hits.recordBone
                                                                : hits.skinBone;
        if (modified) {
            if (hits.bareBone != wem::kInvalidNode)
                return pick({Kind::Bone, hits.bareBone});
            if (hits.record)
                return pick(*hits.record);
            if (hits.skinBone != wem::kInvalidNode)
                return pick(hits.skinBody != 0 ? PhysicsPick{Kind::Body, hits.skinBody}
                                               : PhysicsPick{Kind::Bone, hits.skinBone});
            return click;
        }
        make(bone);
        click.pick = {Kind::Bone, bone};
        return click;
    }
    // Body: a bare dot wins over a body it stands in.
    if (hits.bareBone != wem::kInvalidNode)
        return modified ? pick({Kind::Bone, hits.bareBone}) : make(hits.bareBone);
    if (hits.record)
        return pick(*hits.record);
    if (hits.skinBone != wem::kInvalidNode) {
        if (hits.skinBody != 0)
            return pick({Kind::Body, hits.skinBody});
        return modified ? pick({Kind::Bone, hits.skinBone}) : make(hits.skinBone);
    }
    return click;
}

} // namespace

ToolClick ClickWithTool(const ToolClickHits& hits, PhysicsTool tool, bool shift, bool ctrl, bool drag) {
    if (hits.handle) {
        ToolClick click;
        click.kind = ToolClickKind::Handle;
        return click;
    }
    ToolClick click = Clicked(hits, tool, shift || ctrl);
    // A drag makes only where the click would; from anywhere else, and with a
    // modifier, it is the box or the lasso.
    if (drag && click.kind != ToolClickKind::Make) {
        click = {};
        click.kind = ToolClickKind::Marquee;
    }
    return click;
}

} // namespace whiteout::flakes::edit
