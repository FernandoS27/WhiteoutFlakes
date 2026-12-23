// G-U1 (EDIT_MODE_SKIN_UX_PLAN.md): the editor's one selection rule.
//
// CombineOf is the whole of what Shift, Ctrl and both do, for every gesture;
// CombineInto and the per-mesh pair are how every overlay applies it. The
// Skin, Mesh and Nodes overlays, the saved sets, the Problems counts and By
// Bone all go through these, so this table is the rule everywhere.

#include "edit/select_combine.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace whiteout::flakes;
using edit::CombineInto;
using edit::CombineOf;
using edit::SelectCombine;
using edit::SelectGesture;

namespace {

std::vector<u32> Items(const edit::IndexSelection& picks) {
    return picks.Items();
}

} // namespace

TEST_CASE("U1 the modifier table for every gesture", "[skin][select]") {
    // UX §5.1, row by row: alone, Shift, Ctrl, Ctrl+Shift.
    struct Row {
        SelectGesture gesture;
        SelectCombine alone, shift, ctrl, both;
    };
    const Row rows[] = {
        {SelectGesture::Click, SelectCombine::Replace, SelectCombine::Add, SelectCombine::Toggle, SelectCombine::Remove},
        {SelectGesture::DoubleClick, SelectCombine::Replace, SelectCombine::Add, SelectCombine::Add,
         SelectCombine::Remove},
        {SelectGesture::Drag, SelectCombine::Replace, SelectCombine::Add, SelectCombine::Add, SelectCombine::Remove},
        {SelectGesture::Command, SelectCombine::Replace, SelectCombine::Add, SelectCombine::Add, SelectCombine::Remove},
    };
    for (const Row& row : rows) {
        CHECK(CombineOf(false, false, row.gesture) == row.alone);
        CHECK(CombineOf(false, true, row.gesture) == row.shift);
        CHECK(CombineOf(true, false, row.gesture) == row.ctrl);
        CHECK(CombineOf(true, true, row.gesture) == row.both);
    }
    // The defect this fixes: Ctrl on a drag used to take points away.
    CHECK(CombineOf(true, false, SelectGesture::Drag) != SelectCombine::Remove);
}

TEST_CASE("U1 combining into one set", "[skin][select]") {
    edit::IndexSelection picks;
    picks.SetAll({1, 2, 3});

    SECTION("replace empties first") {
        CHECK(CombineInto(picks, SelectCombine::Replace, {7, 8}));
        CHECK(Items(picks) == std::vector<u32>{7, 8});
    }
    SECTION("add keeps what was there and moves the primary") {
        CHECK(CombineInto(picks, SelectCombine::Add, {3, 9}));
        CHECK(Items(picks) == std::vector<u32>{1, 2, 3, 9});
        CHECK(picks.Primary() == 9);
    }
    SECTION("toggle adds a set that is only partly in") {
        CHECK(CombineInto(picks, SelectCombine::Toggle, {3, 4}));
        CHECK(Items(picks) == std::vector<u32>{1, 2, 3, 4});
    }
    SECTION("toggle takes out a set that is wholly in, and never splits it") {
        CHECK_FALSE(CombineInto(picks, SelectCombine::Toggle, {2, 3}));
        CHECK(Items(picks) == std::vector<u32>{1});
    }
    SECTION("remove takes out only what it names") {
        CHECK_FALSE(CombineInto(picks, SelectCombine::Remove, {2, 5}));
        CHECK(Items(picks) == std::vector<u32>{1, 3});
    }
    SECTION("nothing caught: replace clears and the rest leave it") {
        edit::IndexSelection other = picks;
        CHECK_FALSE(CombineInto(other, SelectCombine::Replace, {}));
        CHECK(other.Empty());
        for (const SelectCombine combine : {SelectCombine::Add, SelectCombine::Toggle, SelectCombine::Remove}) {
            edit::IndexSelection kept = picks;
            CHECK_FALSE(CombineInto(kept, combine, {}));
            CHECK(Items(kept) == std::vector<u32>{1, 2, 3});
        }
    }
    SECTION("remove from an empty set is nothing") {
        edit::IndexSelection none;
        CHECK_FALSE(CombineInto(none, SelectCombine::Remove, {4}));
        CHECK(none.Empty());
    }
}

TEST_CASE("U1 one gesture over several meshes replaces once", "[skin][select]") {
    // A marquee, a saved set or a Problems count can catch points in several
    // meshes: Replace must empty every mesh before any share goes in, or the
    // second mesh's share would throw the first one's away.
    edit::SkinSelection picks;
    picks.Of(0).SetAll({1, 2});
    picks.Of(1).SetAll({5});
    picks.Of(2).SetAll({9});

    // Only the meshes the gesture caught are visited, as every overlay does:
    // mesh 2 is never touched here, so only BeginCombine can empty it.
    const std::vector<std::vector<u32>> caught = {{2, 3}, {6}, {}};
    const auto apply = [&](SelectCombine combine) {
        edit::SkinSelection result = picks;
        edit::BeginCombine(result, combine);
        for (u32 m = 0; m < caught.size(); ++m)
            if (!caught[m].empty())
                CombineInto(result.Of(m), edit::PerMeshCombine(combine), caught[m]);
        return result;
    };

    const edit::SkinSelection replaced = apply(SelectCombine::Replace);
    CHECK(Items(replaced.Of(0)) == std::vector<u32>{2, 3});
    CHECK(Items(replaced.Of(1)) == std::vector<u32>{6});
    CHECK(replaced.Of(2).Empty()); // untouched by the gesture, emptied by Replace

    const edit::SkinSelection added = apply(SelectCombine::Add);
    CHECK(Items(added.Of(0)) == std::vector<u32>{1, 2, 3});
    CHECK(Items(added.Of(1)) == std::vector<u32>{5, 6});
    CHECK(Items(added.Of(2)) == std::vector<u32>{9});

    const edit::SkinSelection removed = apply(SelectCombine::Remove);
    CHECK(Items(removed.Of(0)) == std::vector<u32>{1});
    CHECK(Items(removed.Of(1)) == std::vector<u32>{5});
    CHECK(Items(removed.Of(2)) == std::vector<u32>{9});
}

TEST_CASE("keys keep the same table, in order and once each", "[select][keys]") {
    using edit::SelectCombine;
    std::vector<u32> picks{30, 10};
    edit::CombineKeys(picks, SelectCombine::Add, {20, 10});
    CHECK(picks == std::vector<u32>{10, 20, 30});
    // A toggle holding one that is not picked puts them all in, and then out.
    edit::CombineKeys(picks, SelectCombine::Toggle, {30, 40});
    CHECK(picks == std::vector<u32>{10, 20, 30, 40});
    edit::CombineKeys(picks, SelectCombine::Toggle, {30, 40});
    CHECK(picks == std::vector<u32>{10, 20});
    edit::CombineKeys(picks, SelectCombine::Remove, {20, 50});
    CHECK(picks == std::vector<u32>{10});
    // A box over nothing: alone it clears, with a modifier it does nothing.
    edit::CombineKeys(picks, SelectCombine::Add, {});
    edit::CombineKeys(picks, SelectCombine::Toggle, {});
    edit::CombineKeys(picks, SelectCombine::Remove, {});
    CHECK(picks == std::vector<u32>{10});
    edit::CombineKeys(picks, SelectCombine::Replace, {});
    CHECK(picks.empty());
}
