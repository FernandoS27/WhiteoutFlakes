// ============================================================================
// A tool's own handle, driven frame by frame
// (EDIT_MODE_MODELLING_UX_DESIGN.md §4): the grab's LIFETIME, which is the half
// of `DrawHandle` that arithmetic cannot reach.
//
// `gizmo_math_test` holds the projection and the solves to their claims with no
// ImGui context at all. This one needs the context, because what it is about is
// press, drag and RELEASE -- and the defect it stands against is that the
// release was never handled: the state stayed the handle's after the button
// came up, so the solve ran on every later mouse move and an Extrude arrow let
// go went on following the pointer. No window, no backend and no GPU: a context
// with a display size, mouse events posted by hand, and the background draw
// list to draw into.
// ============================================================================

#include "camera_project.h"
#include "imgui_gizmo.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace whiteout;
using namespace whiteout::flakes;

namespace {

constexpr f32 kWidth = 1280.0f;
constexpr f32 kHeight = 800.0f;

/// One ImGui context and the frames driven through it. The mouse is posted as
/// events, which is the only way in 1.92: `io.MousePos` written directly is
/// overwritten by the queue `NewFrame` drains.
struct Handles {
    tools::CameraProjection projection;

    Handles() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr; // Nothing written beside the test.
        io.DisplaySize = ImVec2(kWidth, kHeight);
        io.DeltaTime = 1.0f / 60.0f;
        // There is no renderer behind this, so the atlas is built here: ImGui
        // refuses a frame whose fonts nobody has built.
        unsigned char* pixels = nullptr;
        int w = 0;
        int h = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
        renderer::Camera camera;
        camera.Reset();
        camera.SetYaw(0.0f);
        camera.SetPitch(0.0f);
        camera.SetTarget(0.0f, 0.0f, 0.0f);
        camera.SetDistance(200.0f);
        projection = tools::MakeCameraProjection(camera, ImVec2(0.0f, 0.0f), ImVec2(kWidth, kHeight));
    }
    ~Handles() {
        tools::ResetGizmo(tools::GizmoOwner::Elements);
        ImGui::DestroyContext();
    }

    /// One frame with the pointer at @p mouse and the left button @p down.
    /// @p options is fed its own result back, as every host does: mid-drag the
    /// handle stands at the value the last frame solved.
    tools::HandleResult Frame(ImVec2 mouse, bool down, tools::HandleOptions& options) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        ImGui::NewFrame();
        const tools::HandleResult result =
            tools::DrawHandle(ImGui::GetBackgroundDrawList(), projection, options);
        ImGui::Render();
        options.value = result.value;
        return result;
    }

    /// Where an arrow handle's head is on screen, which is what a drag grabs.
    ImVec2 HeadOf(const tools::HandleOptions& options) const {
        const f32 stub = tools::WorldSizeForPixels(projection, options.origin,
                                                   options.pixelRadius * options.dpiScale);
        const Vector3f dir = options.direction.normalized();
        ImVec2 px(0.0f, 0.0f);
        REQUIRE(tools::WorldToScreen(projection, options.origin + dir * (options.value + stub), &px));
        return px;
    }
};

/// An arrow up +Z from the origin: Extrude's, and Chamfer's and Border
/// Extrude's but for which way they point.
tools::HandleOptions Arrow() {
    tools::HandleOptions h;
    h.owner = tools::GizmoOwner::Elements;
    h.shape = tools::HandleShape::Arrow;
    h.origin = Vector3f{0, 0, 0};
    h.direction = Vector3f{0, 0, 1};
    h.value = 0.0f;
    return h;
}

} // namespace

TEST_CASE("an arrow's shaft takes a press only where the whole arrow is the handle", "[gizmo][handle]") {
    for (const bool whole : {false, true}) {
        CAPTURE(whole);
        Handles ui;
        tools::HandleOptions h = Arrow();
        h.wholeArrow = whole;
        ImVec2 foot(0.0f, 0.0f);
        REQUIRE(tools::WorldToScreen(ui.projection, h.origin, &foot));
        const ImVec2 head = ui.HeadOf(h);
        const ImVec2 shaft((foot.x + head.x) * 0.5f, (foot.y + head.y) * 0.5f);
        ui.Frame(shaft, false, h);
        CHECK(ui.Frame(shaft, true, h).began == whole);
        // The value follows from where it was taken, with no jump to the head.
        const tools::HandleResult r = ui.Frame(ImVec2(shaft.x, shaft.y - 1.0f), true, h);
        CHECK(r.dragging == whole);
        CHECK(std::abs(r.value) < 1.0f);
        ui.Frame(shaft, false, h);
    }
}

TEST_CASE("a handle let go stands where it was let go", "[gizmo][handle]") {
    // The whole gesture: the head grabbed, dragged up the arrow, released --
    // and then the pointer moved AWAY, which is what the hand does next when it
    // reaches for the caddy or the panel. The value must not move with it.
    Handles ui;
    tools::HandleOptions h = Arrow();
    const ImVec2 head = ui.HeadOf(h);

    // A frame with the pointer on the head and the button up: hovered, held by
    // nobody.
    tools::HandleResult r = ui.Frame(head, false, h);
    CHECK(r.hovered);
    CHECK_FALSE(r.dragging);
    CHECK_FALSE(tools::GizmoIsDragging());

    // Pressed on it: the grab is taken.
    r = ui.Frame(head, true, h);
    CHECK(r.began);
    CHECK(r.dragging);
    CHECK(tools::GizmoIsDragging());

    // Dragged up the screen, which is up the arrow: the value follows.
    r = ui.Frame(ImVec2(head.x, head.y - 120.0f), true, h);
    CHECK(r.dragging);
    CHECK(r.changed);
    const f32 dragged = r.value;
    CHECK(dragged > 1.0f);

    // Let go where it stands. The last frame of the drag reports the end and
    // the value it ended at.
    r = ui.Frame(ImVec2(head.x, head.y - 120.0f), false, h);
    CHECK(r.ended);
    CHECK_FALSE(r.dragging);
    CHECK(r.value == Catch::Approx(dragged));
    // And the grab is DROPPED, so the next press anywhere is a fresh one and
    // nothing else on the frame finds the widget busy.
    CHECK_FALSE(tools::GizmoIsDragging());

    // The pointer moves on with the button up: the handle is not being dragged,
    // reports no change, and still reads the value it was let go at.
    for (const f32 by : {40.0f, -260.0f, 300.0f}) {
        r = ui.Frame(ImVec2(head.x + 180.0f, head.y + by), false, h);
        CHECK_FALSE(r.dragging);
        CHECK_FALSE(r.changed);
        CHECK(r.value == Catch::Approx(dragged));
    }
    CHECK(h.value == Catch::Approx(dragged));
}

TEST_CASE("a ring handle lets go of its grab too", "[gizmo][handle]") {
    // Inset's and Weld's shape: the same lifetime, and the same defect if the
    // release is not handled, since both shapes share the one drag.
    Handles ui;
    tools::HandleOptions h;
    h.owner = tools::GizmoOwner::Elements;
    h.shape = tools::HandleShape::Ring;
    h.origin = Vector3f{0, 0, 0};
    h.direction = Vector3f{1, 0, 0}; // the eye looks down -X, so the ring faces it
    h.radius = 20.0f;
    h.value = 0.0f;

    ImVec2 centre(0.0f, 0.0f);
    REQUIRE(tools::WorldToScreen(ui.projection, h.origin, &centre));
    ImVec2 rim(0.0f, 0.0f);
    REQUIRE(tools::WorldToScreen(ui.projection, h.origin + Vector3f{0, 0, h.radius}, &rim));

    tools::HandleResult r = ui.Frame(rim, true, h);
    REQUIRE(r.began);
    r = ui.Frame(ImVec2(rim.x, rim.y - 60.0f), true, h);
    CHECK(r.dragging);
    const f32 dragged = r.value;
    CHECK(dragged != 0.0f);
    r = ui.Frame(ImVec2(rim.x, rim.y - 60.0f), false, h);
    CHECK(r.ended);
    CHECK_FALSE(tools::GizmoIsDragging());
    // Away, button up: nothing more happens to it.
    r = ui.Frame(ImVec2(centre.x + 400.0f, centre.y), false, h);
    CHECK_FALSE(r.changed);
    CHECK(r.value == Catch::Approx(dragged));
}

TEST_CASE("an axis is turned by either of its ends", "[gizmo][handle]") {
    // The axis stands up, across the eye.
    for (const bool far : {false, true}) {
        CAPTURE(far);
        Handles ui;
        tools::HandleOptions h;
        h.owner = tools::GizmoOwner::Elements;
        h.shape = tools::HandleShape::Aim;
        h.value = 40.0f;
        const auto px = [&](const Vector3f& at) {
            ImVec2 p(0.0f, 0.0f);
            REQUIRE(tools::WorldToScreen(ui.projection, at, &p));
            return p;
        };
        const f32 side = far ? -1.0f : 1.0f;
        const auto turn = [&](ImVec2 mouse, bool down) {
            const tools::HandleResult r = ui.Frame(mouse, down, h);
            h.direction = r.direction;
            return r;
        };
        // Taken a little off its middle, it does not jump.
        const ImVec2 end = px(Vector3f{0, 0, 40.0f * side});
        const ImVec2 taken(end.x + 3.0f, end.y + 2.0f);
        CHECK(turn(taken, false).hovered);
        tools::HandleResult r = turn(taken, true);
        REQUIRE(r.began);
        CHECK((r.direction - Vector3f{0, 0, 1}).length() < 2e-2f);
        CHECK(r.value == 40.0f);
        // An eighth of a turn round, in the plane of the screen.
        const ImVec2 to = px(Vector3f{0, 28.284f * side, 28.284f * side});
        r = turn(ImVec2(to.x + 3.0f, to.y + 2.0f), true);
        CHECK(r.changed);
        CHECK(r.direction.y == Catch::Approx(0.7071f).margin(2e-2));
        CHECK(r.direction.z == Catch::Approx(0.7071f).margin(2e-2));
        CHECK(r.direction.length() == Catch::Approx(1.0f));
        // Inside the ball the end is on the eye's side of it.
        r = turn(px(Vector3f{0, 0, 10.0f * side}), true);
        CHECK(r.direction.dot(ui.projection.forward) * side < -0.8f);
        const Vector3f left = r.direction;
        r = turn(px(Vector3f{0, 0, 10.0f * side}), false);
        CHECK(r.ended);
        CHECK_FALSE(tools::GizmoIsDragging());
        r = turn(ImVec2(10.0f, 10.0f), false);
        CHECK_FALSE(r.changed);
        CHECK((r.direction - left).length() < 1e-5f);
    }
}

TEST_CASE("a handle that cannot be taken does not light up", "[gizmo][handle]") {
    Handles ui;
    tools::HandleOptions h = Arrow();
    h.inputEnabled = false;
    CHECK_FALSE(ui.Frame(ui.HeadOf(h), false, h).hovered);
    CHECK_FALSE(ui.Frame(ui.HeadOf(h), true, h).began);
}

TEST_CASE("a dropped grab leaves the next press free to take it", "[gizmo][handle]") {
    // The other half of the same defect: a grab never dropped is a grab nobody
    // else can take, because one widget holds one drag. A second gesture on the
    // same handle has to start cleanly.
    Handles ui;
    tools::HandleOptions h = Arrow();
    const ImVec2 head = ui.HeadOf(h);
    ui.Frame(head, true, h);
    ui.Frame(ImVec2(head.x, head.y - 80.0f), true, h);
    const f32 first = h.value;
    ui.Frame(ImVec2(head.x, head.y - 80.0f), false, h);
    REQUIRE(first > 0.0f);
    REQUIRE_FALSE(tools::GizmoIsDragging());

    // The head has moved with the value, so the second grab is taken there.
    const ImVec2 again = ui.HeadOf(h);
    ui.Frame(again, false, h);
    const tools::HandleResult r = ui.Frame(again, true, h);
    CHECK(r.began);
    CHECK(tools::GizmoIsDragging());
    const tools::HandleResult more = ui.Frame(ImVec2(again.x, again.y - 80.0f), true, h);
    CHECK(more.value > first);
}
