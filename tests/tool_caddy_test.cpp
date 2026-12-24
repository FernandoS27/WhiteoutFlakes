// ============================================================================
// The caddy's rows as the hand actually uses them
// (EDIT_MODE_MODELLING_UX_DESIGN.md §3): `BuildToolFields` driven through a
// press, a drag and a RELEASE.
//
// `tool_fields_test` is the field LIST -- which tool asks for what, device-free.
// This is the other half: what one frame of those rows REPORTS, which only an
// ImGui context can answer. The defect it stands against is the release frame:
// the widget returns false there (nothing moved on that frame) while
// `IsItemDeactivatedAfterEdit` names the field that was let go, so the amount
// carried back to the host was a default-constructed 0 and letting go of the
// Height slider snapped the gesture to nothing.
//
// No window of its own past one borderless box, no backend, no GPU.
// ============================================================================

#include "edit/tool_fields.h"
#include "ui/tool_caddy.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;

namespace {

constexpr f32 kItemWidth = 200.0f;

/// One ImGui context, and a frame that draws nothing but the rows handed to it.
/// The box has no title bar and no padding, so the first row starts at the
/// window's own corner and the pointer can be put on it by arithmetic.
struct Rows {
    edit::ElementTools tools;
    f32 frameHeight = 0.0f;

    Rows() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1280.0f, 800.0f);
        io.DeltaTime = 1.0f / 60.0f;
        unsigned char* pixels = nullptr;
        int w = 0;
        int h = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    }
    ~Rows() {
        ImGui::DestroyContext();
    }

    ToolFieldEdit Frame(std::span<const edit::ToolField> fields, const AmountRange& amount, ImVec2 mouse,
                        bool down) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(420.0f, 220.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ToolFieldEdit result;
        if (ImGui::Begin("rows", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoSavedSettings)) {
            frameHeight = ImGui::GetFrameHeight();
            ImGui::PushItemWidth(kItemWidth);
            result = BuildToolFields(fields, tools, amount);
            ImGui::PopItemWidth();
        }
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::Render();
        return result;
    }

    /// A point on the single row, @p across of the way along it.
    ImVec2 On(f32 across) const {
        return ImVec2(kItemWidth * across, frameHeight * 0.5f);
    }
};

/// Extrude's Height alone: the row under test, with the tool's other controls
/// left out so the one widget is the one at the window's corner.
std::vector<edit::ToolField> HeightOnly(const edit::ElementTools& tools) {
    std::vector<edit::ToolField> fields;
    for (const edit::ToolField& field :
         edit::FieldsOf(edit::ToolId::Extrude, edit::MeshLevel::Polygon, tools))
        if (field.kind == edit::FieldKind::Amount)
            fields.push_back(field);
    return fields;
}

/// One of Extrude's rows alone, for the same reason; or, at an edge level, one
/// of the strip's.
std::vector<edit::ToolField> ExtrudeRow(const edit::ElementTools& tools, edit::ToolParam param,
                                        edit::MeshLevel level = edit::MeshLevel::Polygon) {
    std::vector<edit::ToolField> fields;
    const edit::ToolId tool =
        level == edit::MeshLevel::Polygon ? edit::ToolId::Extrude : edit::ToolId::ExtrudeBorder;
    for (const edit::ToolField& field : edit::FieldsOf(tool, level, tools))
        if (field.param == param)
            fields.push_back(field);
    return fields;
}

} // namespace

TEST_CASE("the amount row reports what it is showing on the frame it is let go",
          "[caddy][fields]") {
    Rows ui;
    const std::vector<edit::ToolField> fields = HeightOnly(ui.tools);
    REQUIRE(fields.size() == 1u);
    REQUIRE(fields.front().param == edit::ToolParam::Amount);

    // A bounded plan, so the row is a slider and a click lands somewhere known
    // along it.
    AmountRange amount;
    amount.low = 0.0f;
    amount.high = 10.0f;
    amount.value = 0.0f;

    // A first frame to settle the layout, so the row's height is measured
    // rather than assumed.
    ui.Frame(fields, amount, ImVec2(600.0f, 600.0f), false);
    REQUIRE(ui.frameHeight > 0.0f);

    // The pointer onto the row first, button up: ImGui takes a press on the
    // item it was already hovering, so a frame that both arrives and clicks is
    // a frame nothing happens on -- true of the real mouse too.
    ui.Frame(fields, amount, ui.On(0.75f), false);

    // Pressed three quarters along the slider, then dragged back: the host
    // takes each frame's amount as the gesture's, which is what `SetLiveAmount`
    // does.
    ToolFieldEdit edited = ui.Frame(fields, amount, ui.On(0.75f), true);
    REQUIRE(edited.param == edit::ToolParam::Amount);
    amount.value = edited.amount;
    CHECK(amount.value > 0.0f);

    edited = ui.Frame(fields, amount, ui.On(0.5f), true);
    if (edited.param == edit::ToolParam::Amount)
        amount.value = edited.amount;
    const f32 held = amount.value;
    CHECK(held > 0.0f);

    // Let go. The row reports the release and names itself -- and the amount it
    // carries must be the one on screen, not a zero nobody asked for.
    edited = ui.Frame(fields, amount, ui.On(0.5f), false);
    CHECK(edited.released);
    REQUIRE(edited.param == edit::ToolParam::Amount);
    CHECK(edited.amount == Catch::Approx(held));

    // Which is the whole point: a host that writes every reported amount back
    // is left where the hand put it.
    amount.value = edited.amount;
    CHECK(amount.value == Catch::Approx(held));

    // And a frame after that, with nothing touched, changes nothing.
    edited = ui.Frame(fields, amount, ImVec2(600.0f, 600.0f), false);
    CHECK_FALSE(edited.Changed());
    CHECK_FALSE(edited.released);
}

TEST_CASE("the harness can work a plain slider", "[caddy][fields]") {
    // The control for the case above: if THIS fails the harness is wrong, not
    // the rows. A bare ImGui slider in the same box, pressed and dragged the
    // same way.
    Rows ui;
    f32 value = 0.0f;
    bool moved = false;
    const auto frame = [&](ImVec2 mouse, bool down) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(420.0f, 220.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        if (ImGui::Begin("rows", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoSavedSettings)) {
            ui.frameHeight = ImGui::GetFrameHeight();
            ImGui::PushItemWidth(kItemWidth);
            moved = ImGui::SliderFloat("v", &value, 0.0f, 10.0f);
            ImGui::PopItemWidth();
        }
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::Render();
    };
    frame(ImVec2(600.0f, 600.0f), false);
    frame(ui.On(0.75f), false);
    frame(ui.On(0.75f), true);
    CHECK(moved);
    CHECK(value > 0.0f);
}

TEST_CASE("a number's reset puts it back, and is inert while it is there", "[caddy][fields]") {
    Rows ui;
    const std::vector<edit::ToolField> fields = ExtrudeRow(ui.tools, edit::ToolParam::ExtrudeTwist);
    REQUIRE(fields.size() == 1u);
    const ImVec2 away(600.0f, 600.0f);
    ui.Frame(fields, AmountRange{}, away, false);
    REQUIRE(ui.frameHeight > 0.0f);
    // The number gave up a square at the end of the item width for it.
    const ImVec2 button(kItemWidth - ui.frameHeight * 0.5f, ui.frameHeight * 0.5f);

    // Onto the button, press, let go: what the frames reported, together.
    const auto click = [&] {
        ToolFieldEdit seen;
        for (const bool down : {false, true, false})
            if (const ToolFieldEdit edited = ui.Frame(fields, AmountRange{}, button, down); edited.Changed())
                seen = edited;
        ui.Frame(fields, AmountRange{}, away, false);
        return seen;
    };

    CHECK_FALSE(click().Changed());
    CHECK(ui.tools.extrudeTwist == 0.0f);

    // Off the default, one click is the way back, reported as a change let go
    // of, so the host re-plans the open gesture on it.
    ui.tools.extrudeTwist = 135.0f;
    const ToolFieldEdit reset = click();
    CHECK(reset.param == edit::ToolParam::ExtrudeTwist);
    CHECK(reset.released);
    CHECK(reset.replans);
    CHECK(ui.tools.extrudeTwist == edit::ElementTools{}.extrudeTwist);
}

TEST_CASE("each number of an edge's strip is read, dragged and put back on its own", "[caddy][fields]") {
    using P = edit::ToolParam;
    struct Row {
        P param;
        f32 edit::ElementTools::* field;
    };
    for (const Row& row : {Row{P::EdgeAngle, &edit::ElementTools::edgeAngle},
                           Row{P::EdgeCurl, &edit::ElementTools::edgeCurl},
                           Row{P::EdgeTaper, &edit::ElementTools::edgeTaper},
                           Row{P::EdgeTwist, &edit::ElementTools::edgeTwist},
                           Row{P::EdgeBend, &edit::ElementTools::edgeBend}}) {
        CAPTURE(static_cast<u32>(row.param));
        Rows ui;
        const std::vector<edit::ToolField> fields = ExtrudeRow(ui.tools, row.param, edit::MeshLevel::Edge);
        REQUIRE(fields.size() == 1u);
        const ImVec2 away(600.0f, 600.0f);
        ui.Frame(fields, AmountRange{}, away, false);
        // Pressed near the slider's right end, which is well over the default.
        ui.Frame(fields, AmountRange{}, ui.On(0.7f), false);
        const ToolFieldEdit moved = ui.Frame(fields, AmountRange{}, ui.On(0.7f), true);
        CHECK(moved.param == row.param);
        CHECK(ui.tools.*row.field > 0.0f);
        // The polygons' Extrude keeps its own.
        CHECK(ui.tools.extrudeTaper == 0.0f);
        CHECK(ui.tools.extrudeTwist == 0.0f);
        CHECK(ui.tools.extrudeBend == 0.0f);
        CHECK(ui.Frame(fields, AmountRange{}, ui.On(0.7f), false).replans);
        ui.Frame(fields, AmountRange{}, away, false);
        const ImVec2 button(kItemWidth - ui.frameHeight * 0.5f, ui.frameHeight * 0.5f);
        for (const bool down : {false, true, false})
            ui.Frame(fields, AmountRange{}, button, down);
        CHECK(ui.tools.*row.field == 0.0f);
    }
}

TEST_CASE("The tool box stands whole inside the 3D view, wherever the selection is") {
    Rows context;
    ImGui::NewFrame();
    const ImVec2 lo(200.0f, 150.0f);
    const ImVec2 hi(1000.0f, 780.0f);
    const ImVec2 size(260.0f, 300.0f);
    for (const ImVec2 at : {ImVec2(200.0f, 150.0f), ImVec2(1000.0f, 150.0f), ImVec2(200.0f, 780.0f),
                            ImVec2(1000.0f, 780.0f), ImVec2(600.0f, 460.0f), ImVec2(5000.0f, -5000.0f)}) {
        const ImVec2 pos = PlaceBeside(at, 40.0f, size, lo, hi);
        INFO("at " << at.x << ", " << at.y);
        CHECK(pos.x >= lo.x);
        CHECK(pos.y >= lo.y);
        CHECK(pos.x + size.x <= hi.x);
        CHECK(pos.y + size.y <= hi.y);
    }
    // Beside it, on the side with the room.
    CHECK(PlaceBeside(ImVec2(400.0f, 460.0f), 40.0f, size, lo, hi).x == 440.0f);
    CHECK(PlaceBeside(ImVec2(900.0f, 460.0f), 40.0f, size, lo, hi).x == 600.0f);
    CHECK(PlaceBeside(ImVec2(675.0f, 460.0f), 60.0f, size, lo, hi).x == 355.0f);
    // No room for it at all: its top left corner, where its first rows are.
    const ImVec2 tight = PlaceBeside(ImVec2(300.0f, 300.0f), 40.0f, ImVec2(900.0f, 900.0f), lo, hi);
    CHECK(tight.x < 220.0f);
    CHECK(tight.y < 170.0f);
    ImGui::EndFrame();
}
