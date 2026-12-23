// A tool's own undo beside the model's (edit/tool_history.h): the last thing
// done is undone first, whoever it belongs to, and redone in the order it was
// done.

#include "edit/edit_session.h"
#include "edit/journal_clock.h"
#include "edit/node_edits.h"
#include "edit/tool_history.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace {

using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
using edit::StepOwner;

/// A tool whose settings are one number, on a model whose edits rename its
/// bone.
struct Bench {
    edit::EditSession session;
    edit::ToolHistory<int> history;
    int value = 0;

    Bench() : session(Fixture(), wem::ProfileId::Wc3Reforged) {}

    static wem::Document Fixture() {
        wem::Document document;
        wem::Node& bone = document.models.emplace_back().nodes.nodes.emplace_back();
        bone.kind = wem::NodeKind::Bone;
        bone.name = "0";
        bone.parent = wem::kInvalidNode;
        return document;
    }
    void Set(int to, u64 press = 0) {
        history.Push(value, session.Clock(), press);
        value = to;
    }
    void Edit(const std::string& name) {
        wem::NodeTree& tree = session.Document().models[0].nodes;
        edit::NodeProps props = edit::CaptureNodeProps(tree, 0);
        props.name = name;
        REQUIRE(session.Commit(edit::SetNodeProps(tree, 0, props)));
    }
    const std::string& Name() const {
        return session.Document().models[0].nodes.nodes[0].name;
    }
    bool Undo() {
        history.Follow(value, session.Clock());
        const StepOwner owner = history.NextUndo(session.Clock());
        if (owner == StepOwner::Tool)
            return history.Undo(value, session.Clock());
        if (owner == StepOwner::None || !session.Undo())
            return false;
        history.Follow(value, session.Clock());
        return true;
    }
    bool Redo() {
        history.Follow(value, session.Clock());
        const StepOwner owner = history.NextRedo(session.Clock());
        if (owner == StepOwner::Tool)
            return history.Redo(value, session.Clock());
        if (owner == StepOwner::None || !session.Redo())
            return false;
        history.Follow(value, session.Clock());
        return true;
    }
    std::string State() const {
        return std::to_string(value) + Name();
    }
};

} // namespace

TEST_CASE("settings and model step back in the order they were done, and forward again", "[workshop][history]") {
    Bench b;
    b.Set(1);
    b.Edit("A");
    b.Set(2);
    b.Set(3);
    b.Edit("B");
    b.Set(4);
    REQUIRE(b.State() == "4B");
    for (const char* state : {"3B", "3A", "2A", "1A", "10", "00"}) {
        REQUIRE(b.Undo());
        CHECK(b.State() == state);
    }
    CHECK_FALSE(b.Undo());
    for (const char* state : {"10", "1A", "2A", "3A", "3B", "4B"}) {
        REQUIRE(b.Redo());
        CHECK(b.State() == state);
    }
    CHECK_FALSE(b.Redo());
}

TEST_CASE("a new edit where an undone one stood is still the newer", "[workshop][history]") {
    // The journal's cursor is the same before and after: the serials are not.
    Bench b;
    b.Edit("A");
    b.Set(1);
    REQUIRE(b.session.Undo());
    b.Edit("B");
    REQUIRE(b.session.JournalCursor() == 1);
    REQUIRE(b.Undo());
    CHECK(b.State() == "10");
    REQUIRE(b.Undo());
    CHECK(b.State() == "00");
}

TEST_CASE("something done after an undo closes the way forward", "[workshop][history]") {
    Bench b;
    b.Set(1);
    REQUIRE(b.Undo());
    b.Edit("A");
    CHECK_FALSE(b.Redo());
    b.Set(2);
    REQUIRE(b.Undo());
    b.Set(3);
    CHECK_FALSE(b.Redo());
    CHECK(b.value == 3);
}

TEST_CASE("one press is one step", "[workshop][history]") {
    Bench b;
    for (int i = 1; i < 20; ++i)
        b.Set(i, 7);
    b.Set(20, 8);
    REQUIRE(b.Undo());
    CHECK(b.value == 19);
    REQUIRE(b.Undo());
    CHECK(b.value == 0);
    CHECK_FALSE(b.Undo());
}

TEST_CASE("what an edit did to the settings goes and comes with it", "[workshop][history]") {
    Bench b;
    b.Set(1);
    b.Edit("Made");
    b.history.PushWith(b.value, b.session.Clock());
    b.value = 100;
    b.Set(101);
    REQUIRE(b.Undo());
    CHECK(b.State() == "100Made");
    REQUIRE(b.Undo());
    CHECK(b.State() == "10");
    REQUIRE(b.Undo());
    CHECK(b.State() == "00");
    REQUIRE(b.Redo());
    REQUIRE(b.Redo());
    CHECK(b.State() == "100Made");
    REQUIRE(b.Redo());
    CHECK(b.State() == "101Made");
}

TEST_CASE("an edit undone elsewhere takes its settings with it when the tool looks", "[workshop][history]") {
    Bench b;
    b.Set(1);
    b.Edit("Made");
    b.history.PushWith(b.value, b.session.Clock());
    b.value = 100;
    // Another workspace's Ctrl+Z steps the journal alone.
    REQUIRE(b.session.Undo());
    CHECK(b.history.Follow(b.value, b.session.Clock()));
    CHECK(b.State() == "10");
    REQUIRE(b.session.Redo());
    CHECK(b.history.Follow(b.value, b.session.Clock()));
    CHECK(b.State() == "100Made");
    CHECK_FALSE(b.history.Follow(b.value, b.session.Clock()));
}

TEST_CASE("the history keeps its last steps", "[workshop][history]") {
    Bench b;
    for (int i = 1; i <= 100; ++i)
        b.Set(i);
    CHECK(b.history.Steps() == edit::ToolHistory<int>::kDepth);
    while (b.Undo()) {
    }
    CHECK(b.value == 100 - static_cast<int>(edit::ToolHistory<int>::kDepth));
}

namespace {

/// Settings a panel writes where they stand, and a picked row beside them.
struct Watched {
    int value = 0;
    int row = 0;
    bool Same(const Watched& other) const {
        return value == other.value;
    }
};

} // namespace

TEST_CASE("a watched tool's step is what a frame left different", "[workshop][history]") {
    Bench b;
    edit::WatchedHistory<Watched> watch;
    Watched now;
    const auto look = [&](u64 press = 0) { watch.Look(now, b.session.Clock(), press); };
    look();
    look();
    CHECK(watch.NextUndo(b.session.Clock()) == StepOwner::None);

    // Picking a row is no step; the row stands with the settings it had.
    now.row = 3;
    look();
    CHECK(watch.NextUndo(b.session.Clock()) == StepOwner::None);

    // A drag over many frames is one step.
    for (int v = 1; v <= 5; ++v) {
        now.value = v;
        look(7);
    }
    now.row = 9;
    look();
    REQUIRE(watch.Step(now, b.session.Clock(), true));
    CHECK(now.value == 0);
    CHECK(now.row == 3);
    look();
    CHECK(watch.NextUndo(b.session.Clock()) == StepOwner::None);
    REQUIRE(watch.Step(now, b.session.Clock(), false));
    CHECK(now.value == 5);
    look();
    CHECK(watch.NextRedo(b.session.Clock()) == StepOwner::None);
    CHECK(watch.NextUndo(b.session.Clock()) == StepOwner::Tool);
}

TEST_CASE("a drag taken back leaves no step, and neither does a renumbering", "[workshop][history]") {
    Bench b;
    edit::WatchedHistory<Watched> watch;
    Watched now;
    watch.Look(now, b.session.Clock(), 0);
    now.value = 4;
    watch.Look(now, b.session.Clock(), 11);
    now.value = 0;
    watch.Look(now, b.session.Clock(), 11);
    CHECK(watch.NextUndo(b.session.Clock()) == StepOwner::None);
    // The press goes on: what it does after is a step again.
    now.value = 2;
    watch.Look(now, b.session.Clock(), 11);
    CHECK(watch.NextUndo(b.session.Clock()) == StepOwner::Tool);

    now.value = 30;
    watch.Moved(now);
    watch.Look(now, b.session.Clock(), 0);
    REQUIRE(watch.Step(now, b.session.Clock(), true));
    CHECK(now.value == 0);
    CHECK(watch.NextUndo(b.session.Clock()) == StepOwner::None);
}
