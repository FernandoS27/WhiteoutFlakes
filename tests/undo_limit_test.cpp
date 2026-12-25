// The undo list's memory limit, device-free: what an entry keeps is counted
// with each shared array once, the oldest steps go once the list holds more
// than its limit, never one of the last edits, and no place in it shifts.

#include "edit/edit_journal.h"
#include "edit/held_memory.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <set>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

namespace {

/// A strip of @p quads quads: about 4,000 of them are big enough that their
/// arrays, not the records around them, are what an entry weighs.
wem::Mesh Strip(u32 quads) {
    geom::FaceSet set;
    set.vertexCount = 2 * (quads + 1);
    for (u32 q = 0; q < quads; ++q) {
        const u32 a = 2 * q;
        set.addFace(std::vector<u32>{a, a + 2, a + 3});
        set.addFace(std::vector<u32>{a, a + 3, a + 1});
    }
    wem::Mesh mesh;
    mesh.setFaceSet(set);
    const auto positions = mesh.attributes.getOrCreate<Vector3f>(geom::names::kPosition, geom::Domain::Vertex,
                                                                 geom::AttrType::F32x3);
    for (u32 v = 0; v < positions.size(); ++v)
        positions[v] = Vector3f{static_cast<f32>(v / 2), static_cast<f32>(v % 2), 0};
    REQUIRE(mesh.ensureConnectivity().ok());
    return mesh;
}

struct Bench {
    wem::Document document;
    edit::EditJournal journal;
    u32 moves = 0;

    explicit Bench(const edit::JournalLimit& limit) {
        document.models.emplace_back();
        document.models[0].meshes.push_back(Strip(4000));
        journal.SetLimit(limit);
    }
    wem::Mesh& Mesh() {
        return document.models[0].meshes[0];
    }
    /// One edit: a point of the strip put somewhere it never was.
    void Move() {
        edit::MeshGeometryEdit::Change change;
        change.mesh = 0;
        change.before = std::make_shared<const wem::Mesh>(Mesh());
        Mesh().attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex)[7].z =
            static_cast<f32>(++moves);
        change.after = std::make_shared<const wem::Mesh>(Mesh());
        edit::MeshGeometryEdit edit;
        edit.changes.push_back(std::move(change));
        journal.Push(edit::EditStep(std::move(edit)));
    }
    void Select(u32 node) {
        edit::SelectionStep step;
        step.after.nodes.Set(node);
        journal.Push(std::move(step));
    }
    f32 Height() {
        return Mesh().attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex)[7].z;
    }
    usize UndoAll() {
        usize steps = 0;
        while (journal.Undo(document, 0))
            ++steps;
        return steps;
    }
    /// The list's memory counted again from nothing.
    u64 Recount() const {
        u64 bytes = 0;
        std::set<const void*> seen;
        for (usize i = journal.Oldest(); i < journal.Size(); ++i) {
            const edit::HeldMemory held = edit::MemoryOf(*journal.At(i));
            bytes += held.own;
            for (const edit::HeldMemory::Piece& piece : held.shared)
                if (seen.insert(piece.of).second)
                    bytes += piece.bytes;
        }
        return bytes;
    }
};

constexpr u64 kNoLimit = ~u64{0};
constexpr u64 kPositions = 4001 * 2 * sizeof(Vector3f);

} // namespace

TEST_CASE("A move's step keeps the arrays it wrote, and counts a shared one once", "[edit][journal][memory]") {
    Bench bench({kNoLimit, 20});
    bench.Move();
    const u64 first = bench.journal.Bytes();
    // The whole mesh once, and the positions it had a second time.
    CHECK(first > 10 * kPositions);
    bench.Move();
    const u64 second = bench.journal.Bytes() - first;
    CHECK(second >= kPositions);
    CHECK(second < kPositions + 16 * 1024);
    CHECK(bench.journal.Bytes() == bench.Recount());
    // What was undone and written over is let go.
    REQUIRE(bench.journal.Undo(bench.document, 0));
    bench.Select(1);
    CHECK(bench.journal.Bytes() < first + 8 * 1024);
    CHECK(bench.journal.Bytes() == bench.Recount());
}

TEST_CASE("Past the limit the oldest steps go, and the places of the rest stay", "[edit][journal][memory]") {
    Bench bench({40 * kPositions, 20});
    for (u32 i = 0; i < 200; ++i) {
        bench.Move();
        REQUIRE(bench.journal.Cursor() == i + 1);
        REQUIRE(bench.journal.Size() == i + 1);
        REQUIRE(bench.journal.Bytes() <= 40 * kPositions);
    }
    CHECK(bench.journal.Bytes() == bench.Recount());
    const usize oldest = bench.journal.Oldest();
    CHECK(oldest > 160);
    CHECK(oldest <= 180);
    CHECK(bench.journal.At(oldest - 1) == nullptr);
    CHECK(bench.journal.At(oldest) != nullptr);
    CHECK(bench.journal.At(200) == nullptr);
    // Undo stops at the oldest one, with the document as it left it.
    CHECK(bench.UndoAll() == 200 - oldest);
    CHECK(bench.journal.Cursor() == oldest);
    CHECK_FALSE(bench.journal.CanUndo());
    CHECK(bench.Height() == static_cast<f32>(oldest));
    while (bench.journal.Redo(bench.document, 0)) {
    }
    CHECK(bench.Height() == 200.0f);
}

TEST_CASE("The last edits stay whatever they take, and a selection is none of them", "[edit][journal][memory]") {
    Bench bench({1, 20});
    for (u32 i = 0; i < 50; ++i) {
        bench.Move();
        bench.Select(2 * i);
        bench.Select(2 * i + 1);
    }
    usize edits = 0;
    for (usize i = bench.journal.Oldest(); i < bench.journal.Size(); ++i)
        edits += bench.journal.SelectionAt(i) ? 0 : 1;
    CHECK(edits == 20);
    CHECK(bench.journal.Size() == 150);
    // Selections in front of the oldest edit went with the one before it.
    CHECK_FALSE(bench.journal.SelectionAt(bench.journal.Oldest()));
    bench.UndoAll();
    CHECK(bench.Height() == 30.0f);
}

TEST_CASE("A group goes whole or not at all, and never while one is open", "[edit][journal][memory]") {
    Bench bench({1, 3});
    bench.journal.OpenGroup(1, "first");
    for (u32 i = 0; i < 10; ++i)
        bench.Move();
    CHECK(bench.journal.Oldest() == 0);
    bench.journal.CloseGroup();
    CHECK(bench.journal.Oldest() == 0); // one edit of the three
    bench.Move();
    bench.Move();
    CHECK(bench.journal.Oldest() == 0);
    CHECK(bench.journal.LabelOf(1) == "first");
    bench.journal.OpenGroup(2, "second");
    bench.Move();
    bench.Move();
    CHECK(bench.journal.Oldest() == 0);
    bench.journal.CloseGroup();
    CHECK(bench.journal.Oldest() == 10);
    CHECK(bench.journal.LabelOf(1).empty());
    CHECK(bench.journal.LabelOf(2) == "second");
    CHECK(bench.journal.UndoGroup() == 2);
    CHECK(bench.journal.Bytes() == bench.Recount());
}

TEST_CASE("A saved state that was dropped is one the document is no longer at", "[edit][journal][memory]") {
    Bench bench({1, 4});
    bench.Move();
    bench.journal.MarkSavePoint();
    CHECK(bench.journal.AtSavePoint());
    SECTION("with edits after it") {
        for (u32 i = 0; i < 5; ++i)
            bench.Move();
        bench.UndoAll();
        CHECK(bench.journal.Oldest() == 2);
        CHECK_FALSE(bench.journal.AtSavePoint());
        bench.journal.MarkSavePoint();
        CHECK(bench.journal.AtSavePoint());
    }
    SECTION("still reached by undoing everything that is kept") {
        for (u32 i = 0; i < 4; ++i)
            bench.Move();
        CHECK(bench.journal.Oldest() == 1);
        CHECK_FALSE(bench.journal.AtSavePoint());
        bench.UndoAll();
        CHECK(bench.journal.AtSavePoint());
    }
    SECTION("with selections alone in between") {
        bench.Select(1);
        bench.Select(2);
        for (u32 i = 0; i < 4; ++i)
            bench.Move();
        CHECK(bench.journal.Oldest() == 3);
        bench.UndoAll();
        CHECK(bench.journal.AtSavePoint());
    }
}

TEST_CASE("A dropped step still counts as applied", "[edit][journal][memory]") {
    Bench bench({1, 2});
    for (u32 i = 0; i < 6; ++i)
        bench.Move();
    REQUIRE(bench.journal.Oldest() == 4);
    edit::JournalClock clock = bench.journal.Clock();
    CHECK(clock.undo == 6);
    CHECK(clock.redo == 0);
    for (u64 serial = 1; serial <= 6; ++serial)
        CHECK(clock.Applied(serial));
    CHECK_FALSE(clock.Applied(0));
    CHECK_FALSE(clock.Applied(7));
    bench.UndoAll();
    clock = bench.journal.Clock();
    CHECK(clock.undo == 0);
    CHECK(clock.redo == 5);
    CHECK(clock.Applied(4));
    CHECK_FALSE(clock.Applied(5));
}

TEST_CASE("The memory count follows every push, undo, cut and drop", "[edit][journal][memory]") {
    Bench bench({30 * kPositions, 5});
    u32 seed = 7;
    const auto next = [&seed] { return seed = seed * 1664525u + 1013904223u, seed >> 16; };
    u32 group = 0;
    for (u32 i = 0; i < 600; ++i) {
        switch (next() % 8) {
        case 0:
            bench.journal.Undo(bench.document, 0);
            break;
        case 1:
            bench.journal.Redo(bench.document, 0);
            break;
        case 2:
            bench.Select(next() % 9);
            break;
        case 3:
            if (bench.journal.OpenGroupId() == 0)
                bench.journal.OpenGroup(++group, "g");
            else
                bench.journal.CloseGroup();
            break;
        default:
            bench.Move();
        }
        REQUIRE(bench.journal.Bytes() == bench.Recount());
        REQUIRE(bench.journal.Cursor() >= bench.journal.Oldest());
        REQUIRE(bench.journal.Cursor() <= bench.journal.Size());
    }
    CHECK(bench.journal.Oldest() > 0);
}
