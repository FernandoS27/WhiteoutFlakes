// G-U5 (EDIT_MODE_SKIN_UX_PLAN.md): the Skin wheel's rings, device-free.
//
// EDIT_MODE_SKIN_UX_DESIGN.md §4 as the rings build it: the eight sectors of
// each first ring in §4.2's order whatever is enabled, the three directions
// every ring shares, what refuses and says why, what stays up, Bones Here ▸'s
// order, and that every id a ring hands back is one the dispatch can run with
// an argument it can use -- and that every command is offered somewhere.

#include "edit/skin_view.h"
#include "edit/skin_wheel_commands.h"
#include "edit/viewport_profile.h"
#include "edit/wheel_commands.h"

#include <whiteout/models/wem/nodes/tree.h>

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
using edit::SkinRing;
using edit::SkinSubmenu;
using edit::SkinWheelItem;
using C = edit::SkinWheelCommand;

namespace {

/// What a sector does, for comparing a ring against the design's table: the
/// command it runs, or the ring it opens.
struct Does {
    C command = C::None;
    SkinSubmenu opens = SkinSubmenu::None;
    bool operator==(const Does&) const = default;
};

Does Fire(C command) {
    return {command, SkinSubmenu::None};
}
Does Open(SkinSubmenu submenu) {
    return {C::None, submenu};
}

std::vector<Does> SectorsOf(const edit::SkinWheelRing& ring) {
    std::vector<Does> out;
    for (i32 i = 0; i < ring.sectors; ++i) {
        const SkinWheelItem& item = ring.items[static_cast<usize>(i)];
        out.push_back(item.opens != SkinSubmenu::None ? Open(item.opens)
                                                      : Fire(edit::SkinWheelCommandOf(item.id)));
    }
    return out;
}

edit::SkinWheelState Bare() {
    return {};
}

/// Everything on: a primary, a selection, a clipboard, sets, a problem that
/// fired, bones under the pointer and bones the selection carries.
edit::SkinWheelState Full() {
    edit::SkinWheelState s;
    s.selection = true;
    s.primary = 2;
    s.primaryName = "Arm";
    s.anyHidden = true;
    s.clipboard = true;
    s.softenPartner = true;
    s.sets = {"left arm", "belt"};
    s.problems.assign(edit::kSkinProblemKinds, 0);
    s.problems[2] = 12; // over the limit
    s.here = {{2, "Arm", 0.6f, 0x0000FF}, {3, "Hand", 0.4f, 0x00FF00}, {1, "Spine", -1.0f, 0xFF0000}};
    s.carried = {{3, "Hand", 0.3f, 0x00FF00}, {1, "Spine", 0.1f, 0xFF0000}};
    return s;
}

const SkinWheelItem* Find(const edit::SkinWheelRing& ring, C command) {
    for (const SkinWheelItem& item : ring.items)
        if (item.opens == SkinSubmenu::None && edit::SkinWheelCommandOf(item.id) == command)
            return &item;
    return nullptr;
}

/// A little rig:
///   0 Root ─┬ 1 Spine ── 2 Arm ─┬ 3 Hand
///           │                   └ 4 Wrist (Helper) ── 5 Finger
///           └ 6 Other, and 7..13 more bones under the root.
wem::NodeTree Rig() {
    wem::NodeTree tree;
    const auto add = [&](const char* name, u32 parent, wem::NodeKind kind) {
        wem::Node node;
        node.name = name;
        node.parent = parent;
        node.kind = kind;
        node.resetPayloadForKind();
        tree.add(std::move(node));
    };
    add("Root", wem::kInvalidNode, wem::NodeKind::Bone);
    add("Spine", 0, wem::NodeKind::Bone);
    add("Arm", 1, wem::NodeKind::Bone);
    add("Hand", 2, wem::NodeKind::Bone);
    add("Wrist", 2, wem::NodeKind::Helper);
    add("Finger", 4, wem::NodeKind::Bone);
    add("Other", 0, wem::NodeKind::Bone);
    for (u32 n = 7; n < 14; ++n)
        add("Extra", 0, wem::NodeKind::Bone);
    return tree;
}

std::vector<u32> NodesOf(const std::vector<edit::SkinWheelBone>& bones) {
    std::vector<u32> out;
    for (const edit::SkinWheelBone& bone : bones)
        out.push_back(bone.node);
    return out;
}

} // namespace

TEST_CASE("U5 the ring follows the tool and the selection", "[skin][wheel]") {
    CHECK(edit::SkinRingFor(edit::SkinTool::Paint, true) == SkinRing::Paint);
    CHECK(edit::SkinRingFor(edit::SkinTool::Paint, false) == SkinRing::Paint);
    CHECK(edit::SkinRingFor(edit::SkinTool::Select, true) == SkinRing::Selection);
    CHECK(edit::SkinRingFor(edit::SkinTool::Envelopes, true) == SkinRing::Selection);
    CHECK(edit::SkinRingFor(edit::SkinTool::Pose, false) == SkinRing::Empty);
}

TEST_CASE("U5 each first ring is the design's eight, enabled or not", "[skin][wheel]") {
    const std::vector<Does> selection = {Fire(C::Rigid),         Open(SkinSubmenu::SetWeight),
                                         Fire(C::Smooth),        Open(SkinSubmenu::Select),
                                         Open(SkinSubmenu::BonesHere), Fire(C::MirrorWeights),
                                         Open(SkinSubmenu::Replace),   Open(SkinSubmenu::View)};
    const std::vector<Does> empty = {Open(SkinSubmenu::Auto),      Fire(C::SelectByBone),
                                     Fire(C::SelectAll),           Fire(C::ShowAll),
                                     Open(SkinSubmenu::BonesHere), Fire(C::MirrorModel),
                                     Open(SkinSubmenu::Tool),      Open(SkinSubmenu::View)};
    const std::vector<Does> paint = {Fire(C::BrushMode),           Fire(C::BrushMode),
                                     Fire(C::BrushMode),           Fire(C::BrushMode),
                                     Open(SkinSubmenu::BonesHere), Fire(C::BrushMode),
                                     Open(SkinSubmenu::Brush),     Open(SkinSubmenu::View)};
    // The same eight with everything refused and with everything allowed: a
    // refused sector is dim, never absent, so no direction ever moves.
    for (const edit::SkinWheelState& state : {Bare(), Full()}) {
        CHECK(SectorsOf(edit::BuildSkinRing(SkinRing::Selection, state)) == selection);
        CHECK(SectorsOf(edit::BuildSkinRing(SkinRing::Empty, state)) == empty);
        CHECK(SectorsOf(edit::BuildSkinRing(SkinRing::Paint, state)) == paint);
    }
    // Paint's modes, clockwise from N: Add, Smooth, Subtract, Set, -, Sharpen.
    const edit::SkinWheelRing ring = edit::BuildSkinRing(SkinRing::Paint, Full());
    const u32 modes[] = {0, 3, 1, 2, ~0u, 4};
    for (u32 i = 0; i < 6; ++i) {
        if (modes[i] == ~0u)
            continue;
        CHECK(edit::SkinWheelArgOf(ring.items[i].id) == modes[i]);
    }
}

TEST_CASE("U5 S is Bones Here and NW is View in every ring", "[skin][wheel]") {
    for (const SkinRing kind : {SkinRing::Selection, SkinRing::Empty, SkinRing::Paint}) {
        const edit::SkinWheelRing ring = edit::BuildSkinRing(kind, Full());
        REQUIRE(ring.sectors == 8);
        CHECK(ring.items[4].opens == SkinSubmenu::BonesHere);
        CHECK(ring.items[7].opens == SkinSubmenu::View);
    }
}

TEST_CASE("U5 Rigid says why it is refused, and names its bone when it is not", "[skin][wheel]") {
    const edit::SkinWheelRing bare = edit::BuildSkinRing(SkinRing::Selection, Bare());
    const SkinWheelItem* refused = Find(bare, C::Rigid);
    REQUIRE(refused);
    CHECK_FALSE(refused->enabled);
    CHECK(refused->note == "skin.wheel.nobone");

    const edit::SkinWheelRing full = edit::BuildSkinRing(SkinRing::Selection, Full());
    const SkinWheelItem* allowed = Find(full, C::Rigid);
    REQUIRE(allowed);
    CHECK(allowed->enabled);
    // The identity lookup leaves the format as it is, so the note is the key
    // with the bone put in.
    CHECK(allowed->note == "skin.wheel.rigid.note");
    edit::SkinWheelState named = Full();
    named.tr = [](const char* key) {
        return std::string(key) == "skin.wheel.rigid.note" ? "to %s" : key;
    };
    CHECK(Find(edit::BuildSkinRing(SkinRing::Selection, named), C::Rigid)->note == "to Arm");

    // Paste refuses without a clipboard, Show All with nothing hidden.
    CHECK_FALSE(Find(edit::BuildSkinRing(SkinRing::Selection, Bare()), C::PasteWeights)->enabled);
    CHECK_FALSE(Find(edit::BuildSkinRing(SkinRing::Empty, Bare()), C::ShowAll)->enabled);
    CHECK(Find(edit::BuildSkinRing(SkinRing::Empty, Full()), C::ShowAll)->enabled);
}

TEST_CASE("U5 the steps, Smooth and the pips stay up", "[skin][wheel]") {
    const edit::SkinWheelState s = Full();
    CHECK(Find(edit::BuildSkinRing(SkinRing::Selection, s), C::Smooth)->sticky);
    CHECK_FALSE(Find(edit::BuildSkinRing(SkinRing::Selection, s), C::Rigid)->sticky);

    const edit::SkinWheelRing set = edit::BuildSkinSubmenu(SkinSubmenu::SetWeight, s);
    CHECK(Find(set, C::AddTenth)->sticky);
    CHECK(Find(set, C::SubtractTenth)->sticky);
    CHECK_FALSE(Find(set, C::SetWeight)->sticky);
    const edit::SkinWheelRing select = edit::BuildSkinSubmenu(SkinSubmenu::Select, s);
    CHECK(Find(select, C::Grow)->sticky);
    CHECK(Find(select, C::Shrink)->sticky);

    for (const SkinSubmenu pipped : {SkinSubmenu::Brush, SkinSubmenu::View}) {
        for (const SkinWheelItem& item : edit::BuildSkinSubmenu(pipped, s).items) {
            CHECK(item.sticky);
            CHECK(item.check != tools::WheelCheck::None);
        }
    }
    // One view is current: exactly one of View's sectors wears the pip.
    const edit::SkinWheelRing view = edit::BuildSkinSubmenu(SkinSubmenu::View, s);
    u32 on = 0;
    for (i32 i = 0; i < view.sectors; ++i)
        on += view.items[static_cast<usize>(i)].check == tools::WheelCheck::On ? 1u : 0u;
    CHECK(on == 1u);
}

TEST_CASE("U5 Bones Here and Replace are the bones, with their colours", "[skin][wheel]") {
    const edit::SkinWheelState s = Full();
    const edit::SkinWheelRing here = edit::BuildSkinSubmenu(SkinSubmenu::BonesHere, s);
    REQUIRE(here.sectors == 3);
    CHECK(edit::SkinWheelCommandOf(here.items[0].id) == C::PickBone);
    CHECK(edit::SkinWheelArgOf(here.items[0].id) == 2u);
    CHECK(here.items[0].swatch == 0x0000FFu);
    CHECK(here.items[0].label == "Arm  0.60");
    // A bone offered for its place, not a weight, is its name alone.
    CHECK(here.items[2].label == "Spine");
    // The primary wears the pip.
    CHECK(here.items[0].check == tools::WheelCheck::On);
    CHECK(here.items[1].check == tools::WheelCheck::Off);

    const edit::SkinWheelRing replace = edit::BuildSkinSubmenu(SkinSubmenu::Replace, s);
    REQUIRE(replace.sectors == 2);
    CHECK(edit::SkinWheelCommandOf(replace.items[0].id) == C::ReplaceWith);
    CHECK(edit::SkinWheelArgOf(replace.items[0].id) == 3u);

    // Nothing to offer is one dim sector saying so, not an empty ring.
    const edit::SkinWheelRing none = edit::BuildSkinSubmenu(SkinSubmenu::BonesHere, Bare());
    REQUIRE(none.items.size() == 1u);
    CHECK_FALSE(none.items[0].enabled);
}

TEST_CASE("U5 Bones Here: the marker, the point's bones, their neighbours, the last bone", "[skin][wheel]") {
    const wem::NodeTree tree = Rig();
    const std::vector<wem::geom::Influence> point = {{3, 0.3f}, {2, 0.5f}, {1, 0.2f}};
    const std::vector<u32> recent = {6, 0};

    SECTION("over a point") {
        const std::vector<edit::SkinWheelBone> bones = edit::BonesHere(tree, point, wem::kInvalidNode, recent);
        // Heaviest first; then Arm's parent (Spine, already there) and its
        // child bones -- Hand, and Finger under the helper -- then the last
        // primary.
        CHECK(NodesOf(bones) == std::vector<u32>{2, 3, 1, 5, 6});
        CHECK(bones[0].weight == 0.5f);
        CHECK(bones[3].weight < 0.0f);
    }
    SECTION("the marker comes first") {
        const std::vector<edit::SkinWheelBone> bones = edit::BonesHere(tree, point, 6, recent);
        CHECK(NodesOf(bones) == std::vector<u32>{6, 2, 3, 1, 5});
    }
    SECTION("a marker over no point is the dominant bone") {
        const std::vector<edit::SkinWheelBone> bones = edit::BonesHere(tree, {}, 2, recent);
        CHECK(NodesOf(bones) == std::vector<u32>{2, 1, 3, 5, 6});
    }
    SECTION("over nothing, the recent bones") {
        const std::vector<edit::SkinWheelBone> bones = edit::BonesHere(tree, {}, wem::kInvalidNode, recent);
        CHECK(NodesOf(bones) == std::vector<u32>{6, 0});
    }
    SECTION("at most eight") {
        std::vector<wem::geom::Influence> many;
        for (u32 n = 0; n < 14; ++n)
            if (n != 4)
                many.push_back({n, 0.01f * static_cast<f32>(n + 1)});
        const std::vector<edit::SkinWheelBone> bones = edit::BonesHere(tree, many, wem::kInvalidNode, recent);
        REQUIRE(bones.size() == edit::kSkinWheelBones);
        CHECK(bones.front().node == 13u);
        std::set<u32> seen;
        for (const edit::SkinWheelBone& bone : bones)
            CHECK(seen.insert(bone.node).second);
    }
    SECTION("a helper is offered only when the point names it") {
        CHECK(edit::BonesHere(tree, {}, 4, recent).front().node == 6u);
        const std::vector<wem::geom::Influence> onHelper = {{4, 1.0f}};
        CHECK(edit::BonesHere(tree, onHelper, wem::kInvalidNode, recent).front().node == 4u);
    }
}

TEST_CASE("U5 every id a ring hands back is one the dispatch can run", "[skin][wheel]") {
    // Every ring and submenu, under both states; each firing id's argument is
    // checked against what its command reads, and every command must turn up
    // somewhere, so none is dead.
    std::set<C> offered;
    const edit::SkinWheelState full = Full();
    for (const edit::SkinWheelState& state : {Bare(), full}) {
        std::vector<edit::SkinWheelRing> rings;
        for (const SkinRing ring : {SkinRing::Selection, SkinRing::Empty, SkinRing::Paint})
            rings.push_back(edit::BuildSkinRing(ring, state));
        for (u8 sub = 1; sub <= static_cast<u8>(SkinSubmenu::Brush); ++sub)
            rings.push_back(edit::BuildSkinSubmenu(static_cast<SkinSubmenu>(sub), state));
        for (const edit::SkinWheelRing& ring : rings) {
            REQUIRE(ring.sectors <= static_cast<i32>(ring.items.size()));
            for (const SkinWheelItem& item : ring.items) {
                if (item.opens != SkinSubmenu::None || !item.enabled)
                    continue;
                const C command = edit::SkinWheelCommandOf(item.id);
                const u32 arg = edit::SkinWheelArgOf(item.id);
                CAPTURE(static_cast<u32>(command), arg, item.label);
                REQUIRE(command != C::None);
                REQUIRE(command < C::Count);
                offered.insert(command);
                switch (command) {
                case C::SetWeight:
                case C::Strength:
                    CHECK(arg <= 100u);
                    break;
                case C::RecallSet:
                    CHECK(arg < state.sets.size());
                    break;
                case C::PickBone:
                    CHECK(arg < 14u);
                    break;
                case C::ReplaceWith:
                    // The primary's weight goes to ANOTHER bone.
                    CHECK(arg < 14u);
                    CHECK(arg != state.primary);
                    break;
                case C::SetView:
                    CHECK(arg < 6u); // core::WeightViewMode::Count_
                    break;
                case C::PointsShown:
                case C::ShowDepth:
                    CHECK(arg < 3u);
                    break;
                case C::ShowRig:
                    // An emphasis row of the node wheel's own id space.
                    CHECK(arg >= static_cast<u32>(edit::wheel::kShowHierarchy0));
                    CHECK(arg < static_cast<u32>(edit::wheel::kShowRowEnd));
                    break;
                case C::Generate:
                    CHECK(arg <= static_cast<u32>(edit::SkinAutoMethod::RigidPerIsland));
                    break;
                case C::SetTool:
                    CHECK(arg <= static_cast<u32>(edit::SkinTool::Pose));
                    break;
                case C::BrushMode:
                    // The wheel never offers Select: that is the Select tool's
                    // brush, not a paint mode.
                    CHECK(arg < static_cast<u32>(edit::BrushMode::Select));
                    break;
                case C::Falloff:
                    CHECK(arg <= static_cast<u32>(edit::BrushFalloff::Constant));
                    break;
                case C::SelectProblem:
                    CHECK(arg != 0u);
                    CHECK((arg & (arg - 1u)) == 0u); // one kind
                    break;
                default:
                    CHECK(arg == 0u);
                    break;
                }
            }
        }
    }
    for (u8 c = 1; c < static_cast<u8>(C::Count); ++c) {
        CAPTURE(static_cast<u32>(c));
        CHECK(offered.count(static_cast<C>(c)) == 1u);
    }
}

TEST_CASE("the wheel holds every row the viewport bar lists for it", "[skin][wheel][viewport]") {
    // VIEWPORT_MENU_REDESIGN.md §8.7, §9.3. Before this the wheel had no row
    // for the rig at all, and the viewport menu was the only way to Depth.
    edit::SkinWheelState state = Full();
    state.view.bones = false;
    state.view.depth = 1; // Ghost
    state.hierarchyRadius = 2;
    state.dimUnrelated = false;
    state.isolateFocus = true;
    const edit::SkinWheelRing view = edit::BuildSkinSubmenu(SkinSubmenu::View, state);
    // The rig's rows are the tail of View's list: the six views keep their
    // directions, and the first rings, whose lists are full, gain no row.
    const edit::SkinWheelRing& show = view;
    CHECK(view.sectors == 6);
    const auto in = [](const edit::SkinWheelRing& ring, C command, u32 arg) -> const SkinWheelItem* {
        for (const SkinWheelItem& item : ring.items)
            if (item.opens == SkinSubmenu::None && item.id == edit::PackSkinWheel(command, arg))
                return &item;
        return nullptr;
    };
    const auto pipped = [](const SkinWheelItem* item, bool on) {
        REQUIRE(item != nullptr);
        CHECK(item->sticky);
        CHECK(item->check == (on ? tools::WheelCheck::On : tools::WheelCheck::Off));
    };
    for (const edit::ViewRow row : edit::RowsOf(Workspace::Skin)) {
        if (!edit::InfoOf(row).wheel)
            continue;
        INFO(edit::InfoOf(row).key);
        switch (row) {
        case edit::ViewRow::WeightViews:
            for (u32 mode = 0; mode < 6; ++mode)
                CHECK(in(view, C::SetView, mode) != nullptr);
            break;
        case edit::ViewRow::WeightContours:
            CHECK(Find(view, C::Contours) != nullptr);
            break;
        case edit::ViewRow::Points:
            for (u32 which = 0; which < 3; ++which)
                CHECK(in(view, C::PointsShown, which) != nullptr);
            break;
        case edit::ViewRow::HiddenMeshes:
            CHECK(Find(view, C::HiddenMeshes) != nullptr);
            break;
        case edit::ViewRow::Bones:
            pipped(in(show, C::ShowBones, 0), false);
            break;
        case edit::ViewRow::Depth:
            for (u32 depth = 0; depth < 3; ++depth)
                pipped(in(show, C::ShowDepth, depth), depth == 1);
            break;
        case edit::ViewRow::Hierarchy:
            for (u32 hops = 0; hops <= edit::kMaxHierarchyRadius; ++hops)
                pipped(in(show, C::ShowRig, edit::wheel::kShowHierarchy0 + hops), hops == 2);
            break;
        case edit::ViewRow::DimUnrelated:
            pipped(in(show, C::ShowRig, edit::wheel::kShowDimUnrelated), false);
            break;
        case edit::ViewRow::FocusSelection:
            pipped(in(show, C::ShowRig, edit::wheel::kShowFocus), true);
            break;
        default:
            FAIL("no command on the Skin wheel for this row");
        }
    }
    // None of the rig's rows is a sector, and every first ring reaches View.
    for (usize i = 0; i < static_cast<usize>(view.sectors); ++i)
        CHECK(edit::SkinWheelCommandOf(view.items[i].id) == C::SetView);
    for (const SkinRing ring : {SkinRing::Selection, SkinRing::Empty, SkinRing::Paint})
        CHECK(edit::BuildSkinRing(ring, state).items[7].opens == SkinSubmenu::View);
}
