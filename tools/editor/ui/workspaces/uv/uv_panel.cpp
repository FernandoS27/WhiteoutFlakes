#include "ui/workspaces/uv/uv_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_scope.h"
#include "edit/live_symmetry.h"
#include "edit/profile_edits.h"
#include "edit/uv_edits.h"
#include "edit/uv_sets.h"
#include "edit/uv_wheel_commands.h"
#include "export/uv_charts.h"
#include "imgui_palette.h"
#include "localization.h"
#include "ui/button_grid.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/uv/uv_overlay.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/layout.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <set>
#include <string>

namespace whiteout::flakes {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;
namespace wem = ::whiteout::models::wem;

using form_kit::T;
using form_kit::Id;

/// A catalogue sentence with its numbers, formatted into a string: a
/// translation is data, and only ever reaches ImGui as text.
template <class... Args>
std::string Say(const char* key, Args... args) {
    char text[512];
    i18n::Format(text, sizeof(text), key, args...);
    return text;
}

/// A step's name, and what it says beside it.
std::string Titled(const char* key, const std::string& says) {
    return i18n::Formatted("app.label_value", T(key), says.c_str());
}

/// A slider whose value says what it is, as wide as the panel, with its tip.
template <class T>
bool Amount(const char* id, const char* formatKey, const char* tip, T* value, T low, T high, ImGuiDataType type) {
    const bool changed = ImGui::SliderScalar(id, type, value, &low, &high, i18n::tr(formatKey),
                                             ImGuiSliderFlags_AlwaysClamp);
    ui::VerbTip(tip);
    return changed;
}

constexpr ImVec4 kWarn{0.95f, 0.6f, 0.35f, 1.0f};

const char* const kRowKeys[] = {"uv.check.overlapping", "uv.check.flipped", "uv.check.stretched", "uv.check.outside",
                                "uv.check.no_map",      "uv.check.rings",   "uv.check.density", "uv.check.flat_colour"};

} // namespace

UvPanel::UvPanel(UiContext& ctx, UvOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

void UvPanel::Build() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    if (!overlay_.Active() || !session)
        return;
    // The Nodes inspector's frame, as every workspace's panel.
    if (ui::BeginSidePanel(app, Workspace::Uv, T("ribbon.mode.uv"))) {
        BuildHeader(*session);
        overlay_.DrawNoticeRow();
        if (edit::AnySymmetry(*session))
            form_kit::Note("edit.mesh.symmetry.note");
        BuildCheck(*session);
        BuildQuickUnwrap();
        BuildCut(*session);
        BuildUnwrap(*session);
        BuildStraighten(*session);
        BuildPack(*session);
        BuildSets(*session);
        BuildQuestions(*session);
        if (scrollEnd_)
            ImGui::SetScrollY(ImGui::GetScrollMaxY());
    }
    ImGui::End();
}

// ---- What the rows read ----------------------------------------------------------------

const UvPanel::Stats& UvPanel::StatsOf(edit::EditSession& session) {
    const edit::UvViewOptions& options = session.UvView();
    const u64 key = (static_cast<u64>(session.Generation()) << 32) ^
                    (static_cast<u64>(session.SelectionSerial()) << 8) ^ options.set ^
                    (static_cast<u64>(options.packResolution) << 48);
    if (key == stats_.key)
        return stats_;
    Stats out;
    out.key = key;
    const edit::ElementScope scope = overlay_.Scope(session);
    const u32 resolution = options.packResolution != 0 ? options.packResolution : 1024;
    const wem::Document& document = session.Document();
    f64 stretchSum = 0.0;
    u32 stretchCount = 0;
    for (const u32 m : edit::UvMeshes(scope)) {
        const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m);
        const edit::PreparedMesh* prepared = scope.views.Of(m);
        if (!target || !prepared)
            continue;
        const wem::Mesh& view = prepared->View(document.models[session.ModelIndex()], m);
        out.islands += target->islands.count;
        for (u32 island = 0; island < target->islands.count; ++island)
            out.touched += uv::IslandIsFree(view, target->islands, island, options.set) ? 1u : 0u;
        const std::span<const u8> marks =
            view.attributes.get<const u8>(geom::names::uvSeam(options.set), geom::Domain::Edge);
        for (const u8 bit : marks)
            out.marks += bit != 0 ? 1u : 0u;
        // Stretch over the islands the selection reaches, else every one.
        const edit::UvSelection* picks = edit::ActiveUvPicks(session).Find(m);
        std::set<u32> reached;
        if (picks)
            for (const u32 f : picks->faces.Items())
                reached.insert(target->islands.islandOf(f));
        const std::vector<f32> stretch = uv::FaceStretch(view, target->islands, options.set);
        for (u32 f = 0; f < stretch.size(); ++f) {
            if (stretch[f] <= 0.0f || (!reached.empty() && !reached.count(target->islands.islandOf(f))))
                continue;
            stretchSum += stretch[f];
            ++stretchCount;
            out.stretchWorst = std::max(out.stretchWorst, stretch[f]);
        }
        if (out.image.empty()) {
            const u32 image = edit::UvImageOf(document, session.ModelIndex(), session.Profile(), m, options.set);
            if (image < document.textures.size()) {
                out.image = std::filesystem::path(document.textures[image].path).filename().string();
                out.imageIndex = image;
            }
        }
    }
    out.stretchMean = stretchCount != 0 ? static_cast<f32>(stretchSum / stretchCount) : 0.0f;
    out.density = edit::SelectionDensity(scope, resolution);
    stats_ = std::move(out);
    return stats_;
}

// ---- The header and what is wrong ----------------------------------------------------

void UvPanel::BuildHeader(edit::EditSession& session) {
    edit::UvViewOptions& options = session.UvView();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 sets = std::max(1u, edit::UvSetCount(model));
    ImGui::TextUnformatted(T("uv.panel.header.set"));
    for (u32 s = 0; s < sets; ++s) {
        ImGui::SameLine();
        char label[32];
        std::snprintf(label, sizeof(label), "%u##uvheaderset", s);
        const bool active = options.set == s;
        if (active)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::SmallButton(label) && !active) {
            edit::SwitchUvSet(overlay_.Scope(session), s);
            session.RequestRebuild();
        }
        if (active)
            ImGui::PopStyleColor();
    }
    const Stats& stats = StatsOf(session);
    const u32 resolution = options.packResolution != 0 ? options.packResolution : 1024;
    if (stats.imageIndex != ~0u) {
        ui::GoToButton(ctx_, "##gototexture", UiContext::GoToRequest::Kind::Texture, stats.imageIndex);
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::AlignTextToFramePadding();
    }
    ImGui::TextDisabled("%s", Say("uv.panel.header.counts", stats.image.empty() ? "-" : stats.image.c_str(),
                                  static_cast<int>(resolution), static_cast<int>(stats.islands),
                                  static_cast<int>(stats.touched))
                                  .c_str());
}

bool UvPanel::Step(const char* key, ui::Icon icon, const std::string& status, bool open) {
    if (scrollEnd_)
        ImGui::SetNextItemOpen(true);
    const std::string title = status.empty() ? std::string(T(key)) : Titled(key, status);
    return ui::Section(key, icon, open, title.c_str());
}

void UvPanel::BuildCheck(edit::EditSession& session) {
    const edit::UvProblems& problems = edit::CachedProblems(overlay_.Scope(session));
    const u32 wrong = problems.Problems();
    if (!Step("uv.card.check", ui::Icon::ViewProblems, wrong == 0 ? std::string(T("uv.panel.no_problems"))
                                                                  : std::to_string(wrong)))
        return;
    // Run past the rows: a fix moves the session, and these with it.
    std::optional<edit::UvCheckRow> select, fix;
    // What is wrong first; density and flat colour are only worth knowing.
    for (u32 row = 0; row < edit::kUvCheckRows; ++row) {
        const auto which = static_cast<edit::UvCheckRow>(row);
        const usize count = problems.Row(which).size();
        if (count == 0)
            continue;
        ImGui::PushID(static_cast<int>(row));
        ImGui::AlignTextToFramePadding();
        const std::string text = Titled(kRowKeys[row], std::to_string(count));
        if (which >= edit::UvCheckRow::Density)
            ImGui::TextDisabled("%s", text.c_str());
        else
            ImGui::TextColored(ui::ChromeInk(kWarn), "%s", text.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("uv.panel.select").c_str()))
            select = which;
        ui::VerbTip("uv.panel.select.tip");
        // A flat colour is laid out on purpose: nothing to fix.
        if (which != edit::UvCheckRow::FlatColour) {
            ImGui::SameLine();
            if (ImGui::SmallButton(Id("uv.panel.fix").c_str()))
                fix = which;
            ui::VerbTip("uv.panel.fix.tip");
        }
        ImGui::PopID();
    }
    // The clean ones by name, so what was looked for is in sight.
    bool first = true;
    for (u32 row = 0; row < edit::kUvCheckRows; ++row) {
        if (!problems.Row(static_cast<edit::UvCheckRow>(row)).empty())
            continue;
        const char* name = T(kRowKeys[row]);
        if (first)
            ImGui::TextDisabled("%s", T("edit.normals.check.clean"));
        ui::SameLineIfRoom(ImGui::CalcTextSize(name).x);
        ImGui::TextDisabled("%s", name);
        first = false;
    }
    if (problems.stacks != 0)
        ui::WrappedTextDisabled(Say("uv.panel.stacks", static_cast<int>(problems.stacks)).c_str());
    if (select)
        SelectProblem(*select);
    if (fix)
        Fix(*fix);
}

// ---- The steps ------------------------------------------------------------------------

void UvPanel::BuildQuickUnwrap() {
    if (!Step("uv.tool.quick_unwrap", ui::Icon::Auto))
        return;
    static constexpr const char* kPresets[] = {"uv.preset.character", "uv.preset.prop", "uv.preset.hard_surface"};
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 third = (ImGui::GetContentRegionAvail().x - style.ItemSpacing.x * 2.0f) / 3.0f;
    for (u32 p = 0; p < 3; ++p) {
        if (p != 0)
            ImGui::SameLine();
        const bool enabled = p != 1 || ShapeChartsAvailable();
        ImGui::BeginDisabled(!enabled);
        if (ImGui::Button(Id(kPresets[p]).c_str(), ImVec2(third, 0.0f)))
            AskPreset(static_cast<edit::UvPreset>(p));
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", enabled ? T((std::string(kPresets[p]) + ".tip").c_str())
                                            : T("edit.uv.seams.from_shape.unavailable"));
    }
    // What each is for, dim under its button: the name is never the only clue.
    static constexpr const char* kFor[] = {"uv.preset.character.for", "uv.preset.prop.for",
                                           "uv.preset.hard_surface.for"};
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    const f32 x = ImGui::GetCursorPosX();
    // The tallest of the three says where the next line starts.
    f32 bottom = ImGui::GetCursorPosY();
    for (u32 p = 0; p < 3; ++p) {
        if (p != 0)
            ImGui::SameLine(x + (third + style.ItemSpacing.x) * static_cast<f32>(p));
        ui::WrappedText(T(kFor[p]), ImGui::GetCursorPosX() + third);
        bottom = std::max(bottom, ImGui::GetCursorPosY());
    }
    ImGui::PopStyleColor();
    ImGui::SetCursorPosY(bottom);
    if (ui::IconButton("uv.tool.start_over", ui::Icon::Restart, T("uv.tool.start_over")))
        AskStartOver();
    ui::VerbTip("uv.tool.start_over.tip");
}

void UvPanel::BuildCut(edit::EditSession& session) {
    edit::UvViewOptions& options = session.UvView();
    if (!Step("uv.card.cut", ui::Icon::SeamMark, Say("uv.card.cut.status", static_cast<int>(StatsOf(session).marks))))
        return;
    const auto run = [this](auto command, const char* key, bool needs) { overlay_.Run(command, T(key), needs); };
    ui::ButtonGrid verb;
    if (verb("uv.tool.mark_seam", ui::Icon::SeamMark, "uv.tool.mark_seam.tip", hotkeys::Hotkey::UvMarkSeam))
        run([](const edit::ElementScope& s) { return edit::MarkSelection(s, true); }, "uv.tool.mark_seam", true);
    if (verb("uv.tool.clear_seam", ui::Icon::SeamClear, "uv.tool.clear_seam.tip", hotkeys::Hotkey::UvClearSeam))
        run([](const edit::ElementScope& s) { return edit::MarkSelection(s, false); }, "uv.tool.clear_seam", true);
    if (verb("uv.tool.cut_brush", ui::Icon::SeamBrush, "uv.tool.cut_brush.tip", hotkeys::Hotkey::UvCutTool,
             options.tool == edit::UvTool::CutBrush))
        edit::ToggleCutBrush(options);
    if (verb("uv.panel.seams.mirror_marks", ui::Icon::MirrorSelect, "uv.panel.seams.mirror_marks.tip"))
        run([](const edit::ElementScope& s) { return edit::MirrorMarksCmd(s); }, "uv.panel.seams.mirror_marks", false);
    ImGui::Checkbox(Id("uv.tool.mirror").c_str(), &options.mirror);
    ui::VerbTip("uv.tool.mirror.tip");
    ImGui::Spacing();

    // Seams made for you, each by the amount beside it.
    if (ui::VerbWithAmount("uv.tool.by_angle", ui::Icon::AutoSeams, "uv.tool.by_angle.tip")) {
        const f32 angle = options.seamAngle;
        run([angle](const edit::ElementScope& s) { return edit::SeamsByAngleCmd(s, angle); }, "uv.tool.by_angle", false);
    }
    Amount("##uv.angle", "uv.panel.angle", "uv.panel.angle.tip", &options.seamAngle, 10.0f, 120.0f,
           ImGuiDataType_Float);
    // Held, the view draws what the button would cut.
    if (ImGui::IsItemActive())
        overlay_.PreviewAngle();
    const bool charts = ShapeChartsAvailable();
    ImGui::BeginDisabled(!charts);
    if (ui::VerbWithAmount("uv.panel.seams.shape", ui::Icon::Islands,
                           charts ? "uv.panel.seams.shape.tip" : "edit.uv.seams.from_shape.unavailable")) {
        const f32 detail = options.detail;
        run([detail](const edit::ElementScope& s) { return edit::SeamsFromShapeCmd(s, detail); },
            "uv.panel.seams.shape", false);
    }
    Amount("##uv.detail", "uv.panel.seams.detail",
           charts ? "uv.panel.seams.detail.tip" : "edit.uv.seams.from_shape.unavailable", &options.detail, 1.0f, 8.0f,
           ImGuiDataType_Float);
    ImGui::EndDisabled();
    if (ui::IconButton("uv.panel.seams.skeleton", ui::Icon::Nodes, T("uv.panel.seams.skeleton")))
        run([](const edit::ElementScope& s) { return edit::SeamsFromSkeletonCmd(s); }, "uv.panel.seams.skeleton", false);
    ui::VerbTip("uv.panel.seams.skeleton.tip");
}

void UvPanel::BuildUnwrap(edit::EditSession& session) {
    edit::UvViewOptions& options = session.UvView();
    if (!Step("uv.card.unwrap", ui::Icon::Unwrap))
        return;
    ui::ButtonGrid verb;
    if (verb("uv.tool.unwrap", ui::Icon::Unwrap, "uv.tool.unwrap.tip", hotkeys::Hotkey::UvUnwrap))
        overlay_.RunAdjustable(UvOverlay::Adjust::Unwrap);
    // In place, beside the one that lays them out again (§4.3 U1).
    if (verb("uv.tool.resolve", ui::Icon::Restart, "uv.tool.resolve.tip", hotkeys::Hotkey::UvResolve))
        overlay_.RunAdjustable(UvOverlay::Adjust::ReSolve);
    // How both, Live and the presets flatten (U6).
    int method = options.unwrapMethod;
    ImGui::RadioButton(Id("uv.adjust.conformal").c_str(), &method, 0);
    ui::VerbTip("uv.adjust.conformal.tip");
    ui::SameLineForCheckbox(T("uv.adjust.min_stretch"));
    ImGui::RadioButton(Id("uv.adjust.min_stretch").c_str(), &method, 1);
    ui::VerbTip("uv.adjust.min_stretch.tip");
    options.unwrapMethod = static_cast<u8>(method);
    ImGui::Checkbox(Id("uv.window.live").c_str(), &options.live);
    ui::VerbTip("uv.window.live.tip");
    ImGui::Spacing();

    // The projector (§4.1): the shape held open over the faces, about the axis
    // under its name.
    struct Shape {
        u32 arg;
        const char* key;
        ui::Icon icon;
    };
    static constexpr Shape kShapes[] = {{3, "uv.panel.project.box", ui::Icon::PhysBox},
                                        {0, "uv.panel.project.planar", ui::Icon::MakePlanar},
                                        {1, "uv.panel.project.cylinder", ui::Icon::Cylinder},
                                        {2, "uv.panel.project.sphere", ui::Icon::Sphere},
                                        {edit::kProjectView, "uv.panel.project.view", ui::Icon::Perspective}};
    const char* axes[] = {T("uv.panel.project.fit"), "X", "Y", "Z"};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    i32 axis = options.projectAxis;
    if (ImGui::Combo(Id("uv.tool.project").c_str(), &axis, axes, 4))
        options.projectAxis = static_cast<u8>(axis);
    ui::VerbTip("uv.panel.project.axis.tip");
    ui::ButtonGrid project;
    for (const Shape& s : kShapes)
        if (project(s.key, s.icon, s.arg == edit::kProjectView ? "uv.panel.project.view.tip" : "uv.tool.project.tip"))
            overlay_.OpenProjector(s.arg);
}

void UvPanel::BuildStraighten(edit::EditSession& session) {
    edit::UvViewOptions& options = session.UvView();
    const Stats& stats = StatsOf(session);
    if (!Step("uv.card.straighten", ui::Icon::Straighten,
              stats.stretchWorst > 0.0f ? Say("uv.card.straighten.status", static_cast<f64>(stats.stretchMean),
                                              static_cast<f64>(stats.stretchWorst))
                                        : std::string()))
        return;
    const auto run = [this](auto command, const char* key, bool needs) { overlay_.Run(command, T(key), needs); };
    if (ui::VerbWithAmount("uv.tool.relax", ui::Icon::Smooth, "uv.tool.relax.tip", hotkeys::Hotkey::UvRelax)) {
        const u32 passes = options.relaxPasses;
        run([passes](const edit::ElementScope& s) { return edit::RelaxCmd(s, passes); }, "uv.tool.relax", true);
    }
    Amount("##uv.passes", "uv.panel.unwrap.passes", "uv.panel.unwrap.passes.tip", &options.relaxPasses, 1u, 100u,
           ImGuiDataType_U32);
    ui::ButtonGrid verb;
    if (verb("uv.tool.straighten", ui::Icon::Straighten, "uv.tool.straighten.tip", hotkeys::Hotkey::UvStraighten))
        run([](const edit::ElementScope& s) { return edit::StraightenCmd(s); }, "uv.tool.straighten", true);
    if (verb("uv.tool.rectangle", ui::Icon::Rectify, "uv.tool.rectangle.tip", hotkeys::Hotkey::UvRectangle))
        run([](const edit::ElementScope& s) { return edit::RectangleCmd(s); }, "uv.tool.rectangle", true);
    if (verb("uv.tool.pin", ui::Icon::Pin, "uv.tool.pin.tip", hotkeys::Hotkey::UvPin))
        run([](const edit::ElementScope& s) { return edit::Pin(s); }, "uv.tool.pin", true);
    if (verb("uv.tool.unpin_all", ui::Icon::Unlocked, "uv.tool.unpin_all.tip"))
        run([](const edit::ElementScope& s) { return edit::UnpinAll(s); }, "uv.tool.unpin_all", false);
}

void UvPanel::BuildPack(edit::EditSession& session) {
    edit::UvViewOptions& options = session.UvView();
    const Stats& stats = StatsOf(session);
    if (setDensity_ <= 0.0f && stats.density > 0.0f)
        setDensity_ = stats.density;
    if (!Step("uv.card.pack", ui::Icon::Pack,
              stats.density > 0.0f ? Say("uv.card.pack.status", static_cast<f64>(stats.density)) : std::string()))
        return;
    const auto run = [this](auto command, const char* key, bool needs) { overlay_.Run(command, T(key), needs); };
    if (ui::VerbWithAmount("uv.tool.pack", ui::Icon::Pack, "uv.tool.pack.tip", hotkeys::Hotkey::UvPack))
        overlay_.RunAdjustable(UvOverlay::Adjust::Pack);
    Amount("##uv.padding", "uv.panel.layout.padding", "uv.panel.layout.padding.tip", &options.padding, 0u, 32u,
           ImGuiDataType_U32);
    static constexpr const char* kScopes[] = {"uv.pack.scope.auto", "uv.pack.scope.selection",
                                              "uv.pack.scope.everything"};
    i32 scope = static_cast<i32>(options.packScope);
    const char* scopes[] = {T(kScopes[0]), T(kScopes[1]), T(kScopes[2])};
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::Combo("##uv.pack.scope", &scope, scopes, 3))
        options.packScope = static_cast<edit::UvPackScope>(scope);
    ui::VerbTip("uv.pack.scope.tip");
    ImGui::Checkbox(Id("uv.pack.leave_pinned").c_str(), &options.leavePinned);
    ui::VerbTip("uv.pack.leave_pinned.tip");
    ui::SameLineForCheckbox(T("uv.panel.layout.rotate"));
    ImGui::Checkbox(Id("uv.panel.layout.rotate").c_str(), &options.rotate);
    ui::VerbTip("uv.panel.layout.rotate.tip");
    ImGui::Spacing();

    if (ui::VerbWithAmount("uv.tool.set_density", ui::Icon::DensitySet, "uv.panel.set_density.tip",
                           hotkeys::Hotkey::UvSetDensity))
        overlay_.RunSetDensity(setDensity_, options.packResolution);
    ImGui::DragFloat("##uv.setdensity", &setDensity_, 1.0f, 1.0f, 100000.0f, T("uv.panel.set_density"),
                     ImGuiSliderFlags_AlwaysClamp);
    ui::VerbTip("uv.panel.set_density.tip");
    ui::ButtonGrid verb;
    if (verb("uv.tool.density", ui::Icon::DensityMatch, "uv.tool.density.tip", hotkeys::Hotkey::UvMatchDensity)) {
        const u32 r = options.packResolution;
        run([r](const edit::ElementScope& s) { return edit::MatchDensityCmd(s, r); }, "uv.tool.density", true);
    }
    if (verb("uv.tool.lock", ui::Icon::Frozen, "uv.tool.lock.tip", hotkeys::Hotkey::UvLock))
        run([](const edit::ElementScope& s) { return edit::LockCmd(s); }, "uv.tool.lock", true);
    // The map the margin and the densities are measured on.
    static constexpr u32 kSizes[] = {0, 256, 512, 1024, 2048, 4096};
    const auto sizeText = [&](u32 size) {
        return size == 0 ? std::string(T("uv.pack.resolution.texture")) : std::to_string(size);
    };
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##uv.pack.resolution", sizeText(options.packResolution).c_str())) {
        for (const u32 size : kSizes)
            if (ImGui::Selectable(sizeText(size).c_str(), options.packResolution == size))
                options.packResolution = size;
        ImGui::EndCombo();
    }
    ui::VerbTip("uv.pack.resolution.tip");
}

// ---- UV sets (§12) -------------------------------------------------------------------

void UvPanel::AddSet() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    overlay_.Run([&](const edit::ElementScope& scope) -> edit::UvRefusal {
        edit::UvSetEdit edit;
        if (const std::optional<edit::UvSetRefusal> refused = edit::AddUvSet(scope, session->UvView().set, edit))
            return {refused->key, refused->set};
        const u32 active = edit.activeAfter;
        session->Commit(std::move(edit));
        session->UvView().set = active;
        session->UvPicksToChange().KeepFacesOnly();
        session->RequestRebuild();
        return {};
    });
}

void UvPanel::DeleteSet() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const u32 set = session->UvView().set;
    overlay_.Run([&](const edit::ElementScope& scope) -> edit::UvRefusal {
        edit::UvSetEdit edit;
        const std::optional<edit::UvSetRefusal> refusal = edit::DeleteUvSet(scope, set, edit);
        if (refusal) {
            // The reader refusal names its layer and its material: "layer 2
            // of Body" is something to act on, "a material" is not.
            if (!refusal->reader.valid())
                return {refusal->key, refusal->set};
            const wem::Model& model = session->Document().models[session->ModelIndex()];
            std::string name = "?";
            for (const wem::ProfileMaterialSet& materials : model.profileSets)
                if (materials.profile == refusal->reader.profile && refusal->reader.material < materials.materials.size())
                    name = materials.materials[refusal->reader.material].name;
            return {refusal->key, refusal->reader.layer, 0, name};
        }
        session->Commit(std::move(edit));
        session->UvView().set = set > 0 ? set - 1 : 0;
        session->UvPicksToChange().KeepFacesOnly();
        session->RequestRebuild();
        return {};
    });
}

void UvPanel::Occlusion() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    f32 coverage = 0.0f;
    const edit::UvViewOptions options = session->UvView();
    if (overlay_.Run([&](const edit::ElementScope& scope) {
            return edit::UnwrapForOcclusionCmd(scope, options.occlusionPadding, options.detail, &coverage);
        })) {
        session->UvView().set = 1;
        session->RequestRebuild();
        report_ = Say("uv.panel.occlusion.done", static_cast<int>(coverage * 100.0f + 0.5f));
    }
}

void UvPanel::BuildSets(edit::EditSession& session) {
    if (!Step("uv.panel.sets", ui::Icon::Texture, {}, false))
        return;
    edit::UvViewOptions& options = session.UvView();
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const u32 sets = std::max(1u, edit::UvSetCount(model));
    const u32 exported = edit::ExportedUvSets(session.Profile());
    for (u32 s = 0; s < sets; ++s) {
        const std::vector<edit::LayerRef> readers = edit::ReadersOfSet(document, session.ModelIndex(), s);
        std::set<std::pair<u32, u32>> materials;
        for (const edit::LayerRef& r : readers)
            materials.insert({static_cast<u32>(r.profile), r.material});
        const std::string label =
            Say("uv.panel.set.row", static_cast<int>(s), static_cast<int>(readers.size()),
                static_cast<int>(materials.size())) +
            "##uvsetrow" + std::to_string(s);
        const bool authoring = s >= exported;
        if (authoring)
            ImGui::PushStyleColor(ImGuiCol_Text, ui::RowQuietInk(options.set == s));
        if (ui::PickRow(label.c_str(), options.set == s) && options.set != s) {
            edit::SwitchUvSet(overlay_.Scope(session), s);
            session.RequestRebuild();
        }
        if (authoring) {
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", Say("uv.window.set.authoring", T(edit::ProfileNameKey(session.Profile()))).c_str());
        }
        // A coordinate an `.m3` would clamp, said under the set that holds it.
        if (!authoring && wem::IsStarCraft(session.DrawnProfile()))
            if (const u32 past = edit::UvsPastM3Range(model, s); past != 0)
                ImGui::TextColored(ui::ChromeInk(kWarn), "%s",
                                   Say("uv.panel.set.past_m3", static_cast<int>(past)).c_str());
    }
    ui::ButtonGrid verb;
    if (verb("uv.panel.set.add", ui::Icon::Add, "uv.panel.set.add.tip"))
        AddSet();
    if (verb("uv.panel.set.delete", ui::Icon::Delete, "uv.panel.set.delete.tip"))
        DeleteSet();
    const bool charts = ShapeChartsAvailable();
    ImGui::BeginDisabled(!charts);
    if (ui::VerbWithAmount("uv.panel.occlusion.run", ui::Icon::Heat,
                           charts ? "uv.panel.occlusion.run.tip" : "edit.uv.seams.from_shape.unavailable"))
        Occlusion();
    Amount("##uv.occlusion.padding", "uv.panel.layout.padding",
           charts ? "uv.panel.layout.padding.tip" : "edit.uv.seams.from_shape.unavailable", &options.occlusionPadding,
           0u, 32u, ImGuiDataType_U32);
    ImGui::EndDisabled();
    ui::WrappedText(T("uv.panel.occlusion.note"));
    // Transfer is Materials' now (§12): the images and the layers it rewrites
    // live there.
    if (ImGui::SmallButton(T("uv.panel.rebake.link"))) {
        ctx_.texturesTabRequested = true;
        ctx_.app.Edit().SetWorkspace(Workspace::Materials);
    }
    if (!report_.empty())
        ui::WrappedText(report_.c_str());
}

// ---- The questions -------------------------------------------------------------------

void UvPanel::AskPreset(edit::UvPreset preset) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::ElementScope scope = overlay_.Scope(*session);
    const bool selected = !edit::ActiveUvPicks(*session).EmptyAt(session->UvView().level);
    const u32 replaces = selected ? 0u : edit::PresetReplaces(scope);
    if (replaces == 0) {
        overlay_.Run([preset](const edit::ElementScope& s) { return edit::PresetCmd(s, preset); });
        return;
    }
    askPreset_ = preset;
    askCount_ = replaces;
}

void UvPanel::AskStartOver() {
    askStartOver_ = true;
}

void UvPanel::SelectProblem(edit::UvCheckRow row) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::ElementScope scope = overlay_.Scope(*session);
    edit::UvNext next;
    next.kind = edit::UvNextKind::Select;
    for (const edit::UvProblemRef& r : edit::CachedProblems(scope).Row(row)) {
        auto part = std::find_if(next.parts.begin(), next.parts.end(),
                                 [&](const edit::UvNext::Part& p) { return p.mesh == r.mesh; });
        if (part == next.parts.end()) {
            next.parts.push_back({r.mesh, {}, {}});
            part = next.parts.end() - 1;
        }
        part->faces.push_back(r.face);
    }
    edit::SelectNext(scope, next);
}

void UvPanel::Fix(edit::UvCheckRow row) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    if (row == edit::UvCheckRow::Overlapping) {
        // An overlap between two islands nobody has touched is the file's own:
        // asked once before moving what was shipped (§11).
        u32 shipped = 0;
        bool touchedAny = false;
        for (const auto& [a, b] : edit::CachedProblems(overlay_.Scope(*session)).overlapPairs) {
            shipped += !a.touched && !b.touched ? 1u : 0u;
            touchedAny = touchedAny || a.touched || b.touched;
        }
        if (shipped != 0 && !touchedAny) {
            askShipped_ = true;
            askCount_ = shipped;
            return;
        }
    }
    overlay_.Run([row](const edit::ElementScope& s) { return edit::FixCmd(s, row, false); });
}

void UvPanel::BuildQuestions(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const auto ask = [&](const char* id, const std::string& question, const char* yes, auto onYes, bool& pending) {
        if (pending && !ImGui::IsPopupOpen(id))
            ImGui::OpenPopup(id);
        if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            return;
        ui::WrappedText(question.c_str(), 360.0f);
        if (ImGui::Button(T(yes))) {
            pending = false;
            ImGui::CloseCurrentPopup();
            onYes();
        }
        ImGui::SameLine();
        if (ImGui::Button(T("uv.ask.cancel"))) {
            pending = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    };
    bool preset = askPreset_.has_value();
    ask("##uvaskpreset", Say("uv.ask.preset", static_cast<int>(askCount_), model.name.c_str()), "uv.ask.preset.yes",
        [&] {
            const edit::UvPreset which = *askPreset_;
            overlay_.Run([which](const edit::ElementScope& s) { return edit::PresetCmd(s, which); });
        },
        preset);
    if (!preset)
        askPreset_.reset();
    ask("##uvaskstartover", Say("uv.ask.start_over", model.name.c_str()), "uv.tool.start_over",
        [&] { overlay_.Run([](const edit::ElementScope& s) { return edit::ClearSetCmd(s); }); }, askStartOver_);
    ask("##uvaskshipped", Say("uv.ask.shipped", static_cast<int>(askCount_)), "uv.ask.shipped.yes",
        [&] {
            overlay_.Run([](const edit::ElementScope& s) {
                return edit::FixCmd(s, edit::UvCheckRow::Overlapping, true);
            });
        },
        askShipped_);
}

} // namespace whiteout::flakes
