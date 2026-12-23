#include "edit/skin_wheel_commands.h"

#include "edit/skin_bone_tree.h"
#include "edit/skin_view.h"
#include "edit/wheel_commands.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;
using C = SkinWheelCommand;
using tools::WheelCheck;

namespace {

/// The Problems kinds' own lines, "%u over the limit", by bit index.
constexpr const char* kProblemKeys[kSkinProblemKinds] = {
    "skin.problem.unskinned",      "skin.problem.unnormalised", "skin.problem.overlimit",
    "skin.problem.nonbone",        "skin.problem.writtendiffers", "skin.problem.disagrees",
    "skin.problem.classicmerged",
};

/// Builds one ring's items with the state's lookup at hand.
struct Ring {
    const SkinWheelState& state;
    SkinWheelRing out;

    const char* T(const char* key) const {
        return state.tr(key);
    }
    SkinWheelItem& Add(ui::Icon icon, std::string label, u32 id, bool enabled = true) {
        SkinWheelItem item;
        item.icon = icon;
        item.label = std::move(label);
        item.id = id;
        item.enabled = enabled;
        out.items.push_back(std::move(item));
        return out.items.back();
    }
    SkinWheelItem& Command(ui::Icon icon, const char* key, C command, u32 arg = 0, bool enabled = true) {
        return Add(icon, T(key), PackSkinWheel(command, arg), enabled);
    }
    SkinWheelItem& Opens(ui::Icon icon, const char* key, SkinSubmenu submenu, bool enabled = true) {
        SkinWheelItem& item = Add(icon, T(key), 0, enabled);
        item.opens = submenu;
        return item;
    }
    /// A toggle: its pip, and it stays up so a second can follow.
    SkinWheelItem& Toggle(ui::Icon icon, const char* key, C command, bool on, u32 arg = 0) {
        SkinWheelItem& item = Command(icon, key, command, arg);
        item.check = on ? WheelCheck::On : WheelCheck::Off;
        item.sticky = true;
        return item;
    }
    /// Close the sectors: what follows is the list.
    void EndSectors() {
        out.sectors = static_cast<i32>(out.items.size());
    }
    std::string Format(const char* key, const char* value) const {
        char text[256];
        std::snprintf(text, sizeof(text), T(key), value);
        return text;
    }
    std::string Format(const char* key, f64 value) const {
        char text[256];
        std::snprintf(text, sizeof(text), T(key), value);
        return text;
    }
    bool HasPrimary() const {
        return state.primary != wem::kInvalidNode;
    }
    /// Refuse @p item for want of a primary bone, saying where one comes from.
    void NeedsPrimary(SkinWheelItem& item) const {
        if (HasPrimary())
            return;
        item.enabled = false;
        item.note = T("skin.wheel.nobone");
    }
};

std::string Weighted(const SkinWheelBone& bone) {
    if (bone.weight < 0.0f)
        return bone.name;
    char text[160];
    std::snprintf(text, sizeof(text), "%s  %.2f", bone.name.c_str(), static_cast<f64>(bone.weight));
    return text;
}

/// A value on Set Weight ▸, as its label shows it.
std::string Value(u32 hundredths) {
    if (hundredths == 0 || hundredths == 100)
        return hundredths == 0 ? "0" : "1";
    char text[16];
    std::snprintf(text, sizeof(text), hundredths % 10 == 0 ? "%.1f" : "%.2f",
                  static_cast<f64>(hundredths) / 100.0);
    return text;
}

// ---- The first rings (§4.2) -----------------------------------------------

void SelectionRing(Ring& r) {
    const SkinWheelState& s = r.state;
    // N: Rigid, which names the bone it sends everything to.
    SkinWheelItem& rigid = r.Command(ui::Icon::Rigid, "skin.assign.rigid", C::Rigid);
    if (r.HasPrimary())
        rigid.note = r.Format("skin.wheel.rigid.note", s.primaryName.c_str());
    r.NeedsPrimary(rigid);
    r.NeedsPrimary(r.Opens(ui::Icon::SetWeight, "skin.wheel.set_weight", SkinSubmenu::SetWeight));
    r.Command(ui::Icon::Smooth, "skin.brush.mode.smooth", C::Smooth).sticky = true;
    r.Opens(ui::Icon::SelectAll, "skin.wheel.select", SkinSubmenu::Select);
    r.Opens(ui::Icon::BonesHere, "skin.wheel.bones_here", SkinSubmenu::BonesHere);
    r.Command(ui::Icon::MirrorWeights, "skin.generate.mirror", C::MirrorWeights);
    SkinWheelItem& replace = r.Opens(ui::Icon::ReplaceBone, "skin.assign.replace", SkinSubmenu::Replace);
    r.NeedsPrimary(replace);
    if (replace.enabled && s.carried.empty()) {
        replace.enabled = false;
        replace.note = r.T("skin.wheel.no_other_bones");
    }
    r.Opens(ui::Icon::ViewBone, "viewport.weights.view", SkinSubmenu::View);
    r.EndSectors();

    r.Command(ui::Icon::Normalize, "skin.assign.normalize", C::Normalize);
    r.Command(ui::Icon::Prune, "skin.assign.prune", C::Prune);
    r.Command(ui::Icon::Limit, "skin.assign.limit", C::Limit);
    r.Command(ui::Icon::Unify, "skin.assign.unify", C::Unify);
    SkinWheelItem& soften = r.Command(ui::Icon::Soften, "skin.assign.soften", C::Soften);
    r.NeedsPrimary(soften);
    if (soften.enabled && !s.softenPartner) {
        soften.enabled = false;
        soften.note = r.T("skin.assign.soften.none");
    }
    SkinWheelItem& remove = r.HasPrimary()
                                ? r.Add(ui::Icon::RemoveBone, r.Format("skin.wheel.remove_bone", s.primaryName.c_str()),
                                        PackSkinWheel(C::RemoveBone))
                                : r.Command(ui::Icon::RemoveBone, "skin.assign.remove", C::RemoveBone);
    r.NeedsPrimary(remove);
    r.Command(ui::Icon::Copy, "skin.generate.copy", C::CopyWeights);
    const auto paste = [&](ui::Icon icon, const char* key, C command) {
        SkinWheelItem& item = r.Command(icon, key, command, 0, s.clipboard);
        if (!s.clipboard)
            item.note = r.T("skin.wheel.noclipboard");
    };
    paste(ui::Icon::Paste, "skin.generate.paste", C::PasteWeights);
    paste(ui::Icon::PasteNearest, "skin.generate.pastenearest", C::PasteNearest);
    r.Command(ui::Icon::Hidden, "edit.wheel.hide", C::Hide);
    r.Command(ui::Icon::Isolate, "edit.wheel.isolate", C::Isolate);
    r.Command(ui::Icon::Extents, "edit.wheel.frame", C::Frame);
    r.Command(ui::Icon::LockPoints, "skin.wheel.lock_points", C::LockPoints);
    r.Command(ui::Icon::UnlockPoints, "skin.wheel.unlock_points", C::UnlockPoints);
}

void EmptyRing(Ring& r) {
    const SkinWheelState& s = r.state;
    r.Opens(ui::Icon::Auto, "skin.generate.auto", SkinSubmenu::Auto);
    r.NeedsPrimary(r.Command(ui::Icon::ByBone, "skin.wheel.select_by_bone", C::SelectByBone));
    r.Command(ui::Icon::SelectAll, "edit.wheel.select_all", C::SelectAll);
    SkinWheelItem& show = r.Command(ui::Icon::Visible, "edit.wheel.unhide_all", C::ShowAll, 0, s.anyHidden);
    if (!s.anyHidden)
        show.note = r.T("skin.wheel.nohidden");
    r.Opens(ui::Icon::BonesHere, "skin.wheel.bones_here", SkinSubmenu::BonesHere);
    r.Command(ui::Icon::MirrorWeights, "skin.wheel.mirror_model", C::MirrorModel);
    r.Opens(ui::Icon::Pointer, "skin.wheel.tool", SkinSubmenu::Tool);
    r.Opens(ui::Icon::ViewBone, "viewport.weights.view", SkinSubmenu::View);
    r.EndSectors();

    r.Command(ui::Icon::Extents, "edit.wheel.frame_all", C::FrameAll);
    for (u32 k = 0; k < kSkinProblemKinds && k < s.problems.size(); ++k) {
        if (s.problems[k] == 0)
            continue;
        char count[160];
        std::snprintf(count, sizeof(count), r.T(kProblemKeys[k]), s.problems[k]);
        r.Add(ui::Icon::ViewProblems, r.Format("skin.wheel.select_problem", count),
              PackSkinWheel(C::SelectProblem, SkinProblemBit(k)));
    }
}

void PaintRing(Ring& r) {
    const BrushState& brush = r.state.brush;
    const auto mode = [&](ui::Icon icon, const char* key, BrushMode m) -> SkinWheelItem& {
        SkinWheelItem& item = r.Command(icon, key, C::BrushMode, static_cast<u32>(m));
        item.check = brush.mode == m ? WheelCheck::On : WheelCheck::Off;
        return item;
    };
    mode(ui::Icon::BrushAdd, "skin.brush.mode.add", BrushMode::Add);
    mode(ui::Icon::BrushSmooth, "skin.brush.mode.smooth", BrushMode::Smooth);
    mode(ui::Icon::BrushSubtract, "skin.brush.mode.subtract", BrushMode::Subtract);
    mode(ui::Icon::BrushSet, "skin.brush.mode.set", BrushMode::Set).note =
        r.Format("skin.wheel.paint.set.note", static_cast<f64>(brush.target));
    r.Opens(ui::Icon::BonesHere, "skin.wheel.bones_here", SkinSubmenu::BonesHere);
    mode(ui::Icon::BrushSharpen, "skin.brush.mode.sharpen", BrushMode::Sharpen);
    r.Opens(ui::Icon::Paint, "skin.brush", SkinSubmenu::Brush);
    r.Opens(ui::Icon::ViewBone, "viewport.weights.view", SkinSubmenu::View);
    r.EndSectors();

    // The strengths, with the pip on the nearest.
    constexpr u32 kStrengths[] = {10, 25, 50, 100};
    u32 nearest = kStrengths[0];
    for (const u32 hundredths : kStrengths)
        if (std::abs(static_cast<f32>(hundredths) / 100.0f - brush.strength) <
            std::abs(static_cast<f32>(nearest) / 100.0f - brush.strength))
            nearest = hundredths;
    for (const u32 hundredths : kStrengths) {
        SkinWheelItem& item = r.Add(ui::Icon::None, r.Format("skin.wheel.strength", hundredths / 100.0),
                                    PackSkinWheel(C::Strength, hundredths));
        item.check = hundredths == nearest ? WheelCheck::On : WheelCheck::Off;
    }
}

// ---- The submenus -------------------------------------------------------------

void SetWeightRing(Ring& r) {
    // 1, .75, .5, .25, 0 and .1, then the two steps, which stay up: one click
    // per step (§4.2).
    for (const u32 hundredths : {100u, 75u, 50u, 25u, 0u, 10u})
        r.Add(ui::Icon::SetWeight, Value(hundredths), PackSkinWheel(C::SetWeight, hundredths));
    r.Add(ui::Icon::None, "+0.1", PackSkinWheel(C::AddTenth)).sticky = true;
    r.Add(ui::Icon::None, "-0.1", PackSkinWheel(C::SubtractTenth)).sticky = true;
    r.EndSectors();
    for (SkinWheelItem& item : r.out.items)
        r.NeedsPrimary(item);
}

void SelectRing(Ring& r) {
    r.Command(ui::Icon::SelectAll, "edit.wheel.select_all", C::SelectAll);
    r.Command(ui::Icon::SelectNone, "edit.wheel.clear", C::SelectNone);
    r.Command(ui::Icon::SelectInvert, "edit.wheel.select_inverse", C::SelectInvert);
    r.Command(ui::Icon::Grow, "skin.select.grow", C::Grow).sticky = true;
    r.Command(ui::Icon::Shrink, "skin.select.shrink", C::Shrink).sticky = true;
    r.Command(ui::Icon::Islands, "skin.wheel.islands", C::Islands);
    r.NeedsPrimary(r.Command(ui::Icon::ByBone, "skin.select.bybone", C::SelectByBone));
    r.Command(ui::Icon::MirrorSelect, "skin.mirror.select", C::SelectMirror);
    r.EndSectors();
    r.Command(ui::Icon::SelectLoop, "edit.mesh.select.loop", C::Loop);
    r.Command(ui::Icon::SelectRing, "edit.mesh.select.ring", C::Ring);
    for (u32 i = 0; i < r.state.sets.size(); ++i)
        r.Add(ui::Icon::Sets, r.state.sets[i], PackSkinWheel(C::RecallSet, i));
}

/// Bones Here ▸ and Replace ▸: up to eight bones as sectors, the rest a list.
void BoneRing(Ring& r, const std::vector<SkinWheelBone>& bones, C command, bool pipPrimary, const char* emptyKey) {
    for (const SkinWheelBone& bone : bones) {
        SkinWheelItem& item = r.Add(ui::Icon::None, Weighted(bone), PackSkinWheel(command, bone.node));
        item.swatch = bone.colour;
        if (pipPrimary)
            item.check = bone.node == r.state.primary ? WheelCheck::On : WheelCheck::Off;
    }
    if (bones.empty())
        r.Add(ui::Icon::None, r.T(emptyKey), 0, false);
    r.out.sectors = static_cast<i32>(std::min(r.out.items.size(), kSkinWheelBones));
}

/// View ▸'s tail: the rig, as the node wheel's Show lists it. Rows, so no
/// direction moves and the first rings, whose lists are full, gain none.
/// Bones and Depth are Skin's own; the emphasis rows are the node view's, and
/// Detail is not among them, since bones are all this workspace draws.
void RigRows(Ring& r) {
    const SkinWheelState& s = r.state;
    r.Toggle(ui::Icon::None, "edit.show.bones", C::ShowBones, s.view.bones);
    constexpr const char* kDepths[] = {"edit.show.depth.occlude", "edit.show.depth.ghost", "edit.show.xray"};
    for (u32 depth = 0; depth < 3; ++depth) {
        SkinWheelItem& item = r.Add(ui::Icon::None, std::string(r.T("edit.show.depth")) + ": " + r.T(kDepths[depth]),
                                    PackSkinWheel(C::ShowDepth, depth));
        item.check = s.view.depth == depth ? WheelCheck::On : WheelCheck::Off;
        item.sticky = true;
    }
    NodeViewOptions rig;
    rig.hierarchyRadius = s.hierarchyRadius;
    rig.dimUnrelated = s.dimUnrelated;
    rig.isolateFocus = s.isolateFocus;
    for (const ShowListRow& row : EmphasisRows(rig, /*detail=*/false)) {
        std::string text = r.T(row.key);
        if (row.number >= 0) {
            char label[64];
            std::snprintf(label, sizeof(label), r.T(row.key), row.number);
            text = label;
        }
        SkinWheelItem& item = r.Add(ui::Icon::None, std::move(text), PackSkinWheel(C::ShowRig, row.id));
        item.check = row.on ? WheelCheck::On : WheelCheck::Off;
        item.sticky = true;
    }
}

void ViewRing(Ring& r) {
    const SkinViewOptions& v = r.state.view;
    // A `core::WeightViewMode`, by value: the session names it without
    // including the renderer.
    constexpr u32 kOff = 0, kBone = 1, kInfluences = 2, kCount = 3, kProblems = 4, kStretch = 5;
    const auto mode = [&](ui::Icon icon, const char* key, u32 value) {
        r.Toggle(icon, key, C::SetView, v.view == value, value);
    };
    mode(ui::Icon::ViewBone, "viewport.weights.bone", kBone);
    mode(ui::Icon::ViewInfluences, "viewport.weights.influences", kInfluences);
    mode(ui::Icon::ViewCount, "viewport.weights.count", kCount);
    mode(ui::Icon::ViewProblems, "viewport.weights.problems", kProblems);
    mode(ui::Icon::ViewStretch, "viewport.weights.stretch", kStretch);
    mode(ui::Icon::Hidden, "viewport.weights.off", kOff);
    r.EndSectors();
    r.Toggle(ui::Icon::None, "viewport.weights.contours", C::Contours, v.contours);
    r.Toggle(ui::Icon::None, "skin.wheel.points.selected", C::PointsShown, v.points == 0, 0);
    r.Toggle(ui::Icon::None, "skin.wheel.points.all", C::PointsShown, v.points == 1, 1);
    r.Toggle(ui::Icon::None, "skin.wheel.points.none", C::PointsShown, v.points == 2, 2);
    r.Toggle(ui::Icon::None, "skin.wheel.hidden_meshes", C::HiddenMeshes, v.hiddenMeshes);
    RigRows(r);
}

void AutoRing(Ring& r) {
    r.Command(ui::Icon::Heat, "skin.generate.heat", C::Generate, static_cast<u32>(SkinAutoMethod::Heat));
    r.Command(ui::Icon::Geodesic, "skin.generate.geodesic", C::Generate, static_cast<u32>(SkinAutoMethod::Geodesic));
    r.Command(ui::Icon::Envelope, "skin.generate.envelopes", C::Generate,
              static_cast<u32>(SkinAutoMethod::Envelopes));
    r.Command(ui::Icon::Islands, "skin.generate.rigidisland", C::Generate,
              static_cast<u32>(SkinAutoMethod::RigidPerIsland));
    r.EndSectors();
}

void ToolRing(Ring& r) {
    const SkinTool tool = r.state.tool;
    const auto item = [&](ui::Icon icon, const char* key, SkinTool t) {
        r.Command(icon, key, C::SetTool, static_cast<u32>(t)).check = tool == t ? WheelCheck::On : WheelCheck::Off;
    };
    item(ui::Icon::Pointer, "skin.tool.select", SkinTool::Select);
    item(ui::Icon::Paint, "skin.tool.paint", SkinTool::Paint);
    item(ui::Icon::Envelope, "skin.tool.envelopes", SkinTool::Envelopes);
    item(ui::Icon::Pose, "skin.tool.pose", SkinTool::Pose);
    r.EndSectors();
}

void BrushRing(Ring& r) {
    const BrushState& b = r.state.brush;
    r.Toggle(ui::Icon::Symmetry, "skin.brush.symmetry", C::Symmetry, b.symmetry);
    r.Toggle(ui::Icon::FrontFaces, "skin.brush.frontfaces", C::FrontFaces, b.frontFacesOnly);
    r.Toggle(ui::Icon::Through, "skin.brush.footprint.through", C::Through, b.footprint == BrushFootprint::Through);
    r.Toggle(ui::Icon::Limit, "skin.brush.limit", C::PaintLimit, b.limit);
    r.Toggle(ui::Icon::FalloffSmooth, "skin.wheel.falloff.smooth", C::Falloff, b.falloff == BrushFalloff::Smooth,
             static_cast<u32>(BrushFalloff::Smooth));
    r.Toggle(ui::Icon::FalloffLinear, "skin.wheel.falloff.linear", C::Falloff, b.falloff == BrushFalloff::Linear,
             static_cast<u32>(BrushFalloff::Linear));
    r.Toggle(ui::Icon::FalloffConstant, "skin.wheel.falloff.constant", C::Falloff,
             b.falloff == BrushFalloff::Constant, static_cast<u32>(BrushFalloff::Constant));
    r.EndSectors();
}

} // namespace

SkinRing SkinRingFor(SkinTool tool, bool selection) {
    if (tool == SkinTool::Paint)
        return SkinRing::Paint;
    return selection ? SkinRing::Selection : SkinRing::Empty;
}

SkinWheelRing BuildSkinRing(SkinRing ring, const SkinWheelState& state) {
    Ring r{state, {}};
    switch (ring) {
    case SkinRing::Selection:
        SelectionRing(r);
        break;
    case SkinRing::Empty:
        EmptyRing(r);
        break;
    case SkinRing::Paint:
        PaintRing(r);
        break;
    }
    return std::move(r.out);
}

SkinWheelRing BuildSkinSubmenu(SkinSubmenu submenu, const SkinWheelState& state) {
    Ring r{state, {}};
    switch (submenu) {
    case SkinSubmenu::SetWeight:
        SetWeightRing(r);
        break;
    case SkinSubmenu::Select:
        SelectRing(r);
        break;
    case SkinSubmenu::BonesHere:
        BoneRing(r, state.here, C::PickBone, /*pipPrimary=*/true, "skin.wheel.no_bones");
        break;
    case SkinSubmenu::Replace:
        BoneRing(r, state.carried, C::ReplaceWith, /*pipPrimary=*/false, "skin.wheel.no_other_bones");
        break;
    case SkinSubmenu::View:
        ViewRing(r);
        break;
    case SkinSubmenu::Auto:
        AutoRing(r);
        break;
    case SkinSubmenu::Tool:
        ToolRing(r);
        break;
    case SkinSubmenu::Brush:
        BrushRing(r);
        break;
    case SkinSubmenu::None:
        break;
    }
    return std::move(r.out);
}

std::vector<SkinWheelBone> BonesHere(const wem::NodeTree& tree, std::span<const wem::geom::Influence> point,
                                     u32 marker, std::span<const u32> recent) {
    std::vector<SkinWheelBone> out;
    const auto takes = [&](u32 node) {
        if (node >= tree.size())
            return false;
        // A Bone, or a node the point itself names (§5.2's first rule).
        if (tree.nodes[node].kind == wem::NodeKind::Bone)
            return true;
        return std::any_of(point.begin(), point.end(),
                           [&](const wem::geom::Influence& influence) { return influence.bone == node; });
    };
    const auto offer = [&](u32 node, f32 weight) {
        if (out.size() >= kSkinWheelBones || !takes(node))
            return;
        for (const SkinWheelBone& bone : out)
            if (bone.node == node)
                return;
        SkinWheelBone bone;
        bone.node = node;
        bone.weight = weight;
        out.push_back(std::move(bone));
    };
    const auto weightOf = [&](u32 node) {
        for (const wem::geom::Influence& influence : point)
            if (influence.bone == node)
                return influence.weight;
        return -1.0f;
    };

    // Over nothing, the bones the user was just on.
    if (!takes(marker) && point.empty()) {
        for (const u32 node : recent)
            offer(node, -1.0f);
        return out;
    }
    // 1. The marker under the pointer: the rig is drawn over the surface.
    if (marker < tree.size())
        offer(marker, weightOf(marker));
    // 2. The point's influences, heaviest first.
    std::vector<wem::geom::Influence> heaviest(point.begin(), point.end());
    std::stable_sort(heaviest.begin(), heaviest.end(),
                     [](const wem::geom::Influence& a, const wem::geom::Influence& b) { return a.weight > b.weight; });
    for (const wem::geom::Influence& influence : heaviest)
        if (influence.weight > 0.0f)
            offer(influence.bone, influence.weight);
    // 3. The dominant bone's joint neighbours -- where weight usually has to
    // go -- and then the bone before this one. Dominant as I reads it: the
    // point's heaviest bone, or the marker over no point.
    u32 dominant = takes(marker) ? marker : wem::kInvalidNode;
    for (const wem::geom::Influence& influence : heaviest)
        if (influence.weight > 0.0f && takes(influence.bone)) {
            dominant = influence.bone;
            break;
        }
    if (dominant != wem::kInvalidNode) {
        const u32 parent = ParentBone(tree, dominant);
        if (parent != wem::kInvalidNode)
            offer(parent, weightOf(parent));
        for (const u32 child : ChildBones(tree, dominant))
            offer(child, weightOf(child));
    }
    if (!recent.empty())
        offer(recent.front(), weightOf(recent.front()));
    return out;
}

} // namespace whiteout::flakes::edit
