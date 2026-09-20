// The weight views' slot table and the word that picks a view
// (EDIT_MODE_SKIN_DESIGN.md §4.1, gate S5's device-free half).
//
// A lane of the overlay's record holds a palette SLOT, and a slot is not
// always a node: it is the node on palette Path A, a subset index on Path B,
// and a whole group of bones for a classic pseudo slot. What each one stands
// for is this table, and the shader reads nothing else.

#include <catch2/catch_test_macros.hpp>

#include "core/weight_colour.h"
#include "core/weight_slots.h"

#include <set>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer::core;

namespace {

u32 ColourOf(const WeightSlotTable& table, u32 slot) {
    return table.slots[slot] & kWeightSlotColourMask;
}
u32 BonesOf(const WeightSlotTable& table, u32 slot) {
    return (table.slots[slot] & kWeightSlotCountMask) >> kWeightSlotCountShift;
}
bool IsViewBone(const WeightSlotTable& table, u32 slot) {
    return (table.slots[slot] & kWeightSlotIsViewBone) != 0;
}

} // namespace

TEST_CASE("weight slots: path A resolves the view's bone", "[skin][weights]") {
    // Path A: a slot IS its node.
    std::vector<i32> nodes(12);
    for (i32 n = 0; n < 12; ++n)
        nodes[n] = n;
    const WeightPalette palette{nodes, {}};
    const WeightSlotTable table = BuildWeightSlotTable(palette, 7);

    CHECK(IsViewBone(table, 7));
    for (u32 slot = 0; slot < kWeightSlotCount; ++slot) {
        CAPTURE(slot);
        if (slot != 7)
            CHECK_FALSE(IsViewBone(table, slot));
        if (slot < nodes.size()) {
            CHECK(BonesOf(table, slot) == 1u);
            CHECK(ColourOf(table, slot) == (WeightColour(static_cast<i32>(slot)) & kWeightSlotColourMask));
        }
    }
    // A node nothing binds marks nothing at all.
    const WeightSlotTable none = BuildWeightSlotTable(palette, 99);
    for (u32 slot = 0; slot < kWeightSlotCount; ++slot)
        CHECK_FALSE(IsViewBone(none, slot));
}

TEST_CASE("weight slots: path B resolves through the geoset's subset", "[skin][weights]") {
    // Path B: slot k is `subsetNodeIndices[k]`. Node 7 is slot 2 here, and a
    // geoset whose subset does not hold the view's bone marks nothing — which
    // is the truth, not a gap: nothing in that geoset binds it.
    const std::vector<i32> subset{3, 5, 7, 11};
    const WeightSlotTable table = BuildWeightSlotTable(WeightPalette{subset, {}}, 7);
    CHECK(IsViewBone(table, 2));
    CHECK_FALSE(IsViewBone(table, 0));
    CHECK(ColourOf(table, 1) == (WeightColour(5) & kWeightSlotColourMask));

    const std::vector<i32> other{1, 2, 4};
    const WeightSlotTable missing = BuildWeightSlotTable(WeightPalette{other, {}}, 7);
    for (u32 slot = 0; slot < kWeightSlotCount; ++slot)
        CHECK_FALSE(IsViewBone(missing, slot));
}

TEST_CASE("weight slots: a pseudo slot stands for its whole group", "[skin][weights]") {
    // A classic group of five bones is drawn through one slot holding the
    // group's mean matrix: the shader divides that lane's weight by five,
    // which is the share the game gives each member.
    std::vector<i32> nodes(8);
    for (i32 n = 0; n < 8; ++n)
        nodes[n] = n;
    const std::vector<i32> members{1, 2, 3, 4, 5};
    const std::vector<WeightPalette::Pseudo> pseudo{{8, members}};
    const WeightPalette palette{nodes, pseudo};

    const WeightSlotTable table = BuildWeightSlotTable(palette, 4);
    CHECK(BonesOf(table, 8) == 5u);
    CHECK(IsViewBone(table, 8));
    CHECK(IsViewBone(table, 4)); // its own slot too
    CHECK_FALSE(IsViewBone(table, 6));
    // Its colour is its members' mean, so it reads between them.
    u32 r = 0;
    u32 g = 0;
    u32 b = 0;
    for (const i32 node : members) {
        const u32 colour = WeightColour(node);
        r += colour & 0xFFu;
        g += (colour >> 8) & 0xFFu;
        b += (colour >> 16) & 0xFFu;
    }
    const u32 mean = (r / 5) | ((g / 5) << 8) | ((b / 5) << 16);
    CHECK(ColourOf(table, 8) == (mean & kWeightSlotColourMask));

    // A bone outside the group leaves the pseudo slot alone.
    const WeightSlotTable outside = BuildWeightSlotTable(palette, 7);
    CHECK_FALSE(IsViewBone(outside, 8));
    CHECK(IsViewBone(outside, 7));
}

TEST_CASE("weight slots: a change of bone rewrites bit 28 and nothing else",
          "[skin][weights]") {
    std::vector<i32> nodes(20);
    for (i32 n = 0; n < 20; ++n)
        nodes[n] = n;
    const std::vector<i32> members{2, 9};
    const std::vector<WeightPalette::Pseudo> pseudo{{20, members}};
    const WeightPalette palette{nodes, pseudo};

    WeightSlotTable table = BuildWeightSlotTable(palette, 3);
    const WeightSlotTable before = table;
    MarkWeightBone(table, palette, 9);

    CHECK(IsViewBone(table, 9));
    CHECK(IsViewBone(table, 20)); // the group holds 9
    CHECK_FALSE(IsViewBone(table, 3));
    for (u32 slot = 0; slot < kWeightSlotCount; ++slot) {
        CAPTURE(slot);
        // Everything but the one bit is where it was.
        CHECK((table.slots[slot] & ~kWeightSlotIsViewBone) ==
              (before.slots[slot] & ~kWeightSlotIsViewBone));
    }
    // And the whole table rebuilt at that bone is the same table.
    CHECK(table == BuildWeightSlotTable(palette, 9));
}

TEST_CASE("weight slots: the packed view word", "[skin][weights]") {
    WeightView view;
    view.mode = WeightViewMode::Count;
    view.contours = true;
    view.opacity = 0.5f;
    view.limit = 8;
    const u32 packed = PackWeightView(view);
    CHECK((packed & kWeightViewModeMask) == static_cast<u32>(WeightViewMode::Count));
    CHECK((packed & kWeightViewContours) != 0u);
    CHECK(((packed >> kWeightViewOpacityShift) & 0xFFu) == 128u);
    CHECK(((packed >> kWeightViewLimitShift) & 0xFu) == 8u);
    // Which vertices get a dot rides in the same word (§2.5's Points), and
    // Selected is the default a host that never sets it sends.
    CHECK(((packed >> kWeightViewPointsShift) & kWeightViewPointsMask) ==
          static_cast<u32>(WeightPoints::Selected));
    view.points = WeightPoints::None;
    CHECK(((PackWeightView(view) >> kWeightViewPointsShift) & kWeightViewPointsMask) ==
          static_cast<u32>(WeightPoints::None));
    view.points = WeightPoints::All;
    CHECK(((PackWeightView(view) >> kWeightViewPointsShift) & kWeightViewPointsMask) ==
          static_cast<u32>(WeightPoints::All));
    // And it is a field of its own: setting it moves nothing else.
    view.points = WeightPoints::Selected;
    CHECK(PackWeightView(view) == packed);

    // Off packs to zero, which is what a draw with no weight view sends.
    CHECK(PackWeightView(WeightView{}) != 0u); // the opacity and limit are still there
    WeightView off;
    off.opacity = 0.0f;
    off.limit = 0;
    CHECK((PackWeightView(off) & kWeightViewModeMask) == 0u);
    CHECK_FALSE(WeightView{}.On());
    CHECK(view.On());
}

TEST_CASE("weight colours are distinct and stable", "[skin][weights]") {
    // The panel's swatches and the table's colours come from this one function,
    // so a bone cannot read one colour in the viewport and another in the list.
    std::set<u32> seen;
    for (i32 node = 0; node < 64; ++node) {
        const u32 colour = WeightColour(node);
        CHECK(colour == WeightColour(node)); // stable
        seen.insert(colour);
    }
    // Neighbouring bones land far apart: no two of the first 64 collide.
    CHECK(seen.size() == 64u);
    // No bone is grey, which is what "no bone" reads as.
    CHECK(seen.count(WeightColour(-1)) == 0u);
}
