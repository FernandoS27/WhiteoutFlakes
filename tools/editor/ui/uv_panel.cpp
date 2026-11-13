#include "ui/uv_panel.h"
#include "ui/hotkeys.h"
#include "ui/widgets.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_scope.h"
#include "edit/uv_edits.h"
#include "edit/uv_sets.h"
#include "edit/uv_wheel_commands.h"
#include "export/uv_charts.h"
#include "imgui_palette.h"
#include "localization.h"
#include "ui/material_panel.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"
#include "ui/uv_overlay.h"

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

const char* T(const char* key) {
    return i18n::tr(key);
}

/// @p key's text with the key as its ImGui id: two translations that read the
/// same stay two items.
std::string Id(const char* key) {
    return std::string(T(key)) + "###" + key;
}

/// A catalogue sentence with its numbers, formatted into a string: a
/// translation is data, and only ever reaches ImGui as text.
template <class... Args>
std::string Say(const char* key, Args... args) {
    char text[512];
    std::snprintf(text, sizeof(text), T(key), args...);
    return text;
}

/// A small button that joins the line when it fits and starts the next one
/// when it does not: the 320-pixel panel's rows.
bool Flow(const std::string& label, bool first, bool enabled = true) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 width = ImGui::CalcTextSize(label.c_str(), nullptr, true).x + style.FramePadding.x * 2.0f;
    if (!first) {
        const f32 right = ImGui::GetItemRectMax().x + style.ItemSpacing.x + width;
        if (right <= ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
            ImGui::SameLine();
    }
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::SmallButton(label.c_str());
    ImGui::EndDisabled();
    return pressed && enabled;
}

/// A command's label and the keys that run it, as the three verbs show them.
std::string WithKey(const char* key, hotkeys::Hotkey hotkey) {
    return std::string(T(key)) + "  " + hotkeys::Label(hotkey) + "###" + key;
}

/// The ribbon's tooltip for the same verb.
void VerbTip(const char* tipKey, hotkeys::Hotkey hotkey) {
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(hotkeys::Expand(T(tipKey)).c_str(), hotkey).c_str());
}

constexpr ImVec4 kWarn{0.95f, 0.6f, 0.35f, 1.0f};

const char* const kRowKeys[] = {"uv.check.overlapping", "uv.check.flipped", "uv.check.stretched", "uv.check.outside",
                                "uv.check.no_map",      "uv.check.rings",   "uv.check.density", "uv.check.flat_colour"};

} // namespace

UvPanel::UvPanel(UiContext& ctx, UvOverlay& overlay, MaterialPanel& materials)
    : ctx_(ctx), overlay_(overlay), materials_(materials) {}

void UvPanel::Build() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    if (!overlay_.Active() || !session)
        return;
    // The Nodes inspector's frame, as every workspace's panel.
    if (ui::BeginSidePanel(app, Workspace::Uv, T("ribbon.mode.uv"))) {
        if (scrollEnd_)
            std::fill(std::begin(open_), std::end(open_), true);
        BuildHeader(*session);
        overlay_.DrawNoticeRow();
        ImGui::Separator();
        BuildProblems(*session);
        ImGui::Separator();
        BuildVerbs(*session);
        ImGui::Separator();
        BuildQuickUnwrap(*session);
        ImGui::Separator();
        BuildCards(*session);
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

// ---- The header, the problems, the verbs ------------------------------------------------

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

void UvPanel::BuildProblems(edit::EditSession& session) {
    const edit::UvProblems& problems = edit::CachedProblems(overlay_.Scope(session));
    bool any = false;
    // Every row down to Rings, density and flat colour aside: they are
    // information, in Check.
    for (u32 row = 0; row < static_cast<u32>(edit::UvCheckRow::Density); ++row) {
        const auto which = static_cast<edit::UvCheckRow>(row);
        const u32 count = static_cast<u32>(problems.Row(which).size());
        if (count == 0)
            continue;
        any = true;
        ImGui::PushID(static_cast<int>(row));
        ImGui::TextColored(ui::ChromeInk(kWarn), "%s",
                           Say("uv.panel.problem.row", T(kRowKeys[row]), static_cast<int>(count)).c_str());
        ImGui::SameLine(ImGui::GetContentRegionMax().x - 110.0f);
        if (ImGui::SmallButton(T("uv.panel.select")))
            SelectProblem(which);
        ImGui::SameLine();
        if (ImGui::SmallButton(T("uv.panel.fix")))
            Fix(which);
        ImGui::PopID();
    }
    if (!any)
        ImGui::TextDisabled("%s", T("uv.panel.no_problems"));
}

void UvPanel::BuildVerbs(edit::EditSession& session) {
    edit::UvViewOptions& options = session.UvView();
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 third = (ImGui::GetContentRegionAvail().x - style.ItemSpacing.x * 2.0f) / 3.0f;
    if (ImGui::Button(WithKey("uv.tool.mark_seam", hotkeys::Hotkey::UvMarkSeam).c_str(), ImVec2(third, 0.0f)))
        overlay_.Run([](const edit::ElementScope& s) { return edit::MarkSelection(s, true); }, T("uv.tool.mark_seam"),
                     true);
    VerbTip("uv.tool.mark_seam.tip", hotkeys::Hotkey::UvMarkSeam);
    ImGui::SameLine();
    if (ImGui::Button(WithKey("uv.tool.unwrap", hotkeys::Hotkey::UvUnwrap).c_str(), ImVec2(third, 0.0f)))
        overlay_.RunAdjustable(UvOverlay::Adjust::Unwrap);
    VerbTip("uv.tool.unwrap.tip", hotkeys::Hotkey::UvUnwrap);
    ImGui::SameLine();
    if (ImGui::Button(WithKey("uv.tool.pack", hotkeys::Hotkey::UvPack).c_str(), ImVec2(third, 0.0f)))
        overlay_.RunAdjustable(UvOverlay::Adjust::Pack);
    VerbTip("uv.tool.pack.tip", hotkeys::Hotkey::UvPack);
    ImGui::Checkbox(Id("uv.window.live").c_str(), &options.live);
    ImGui::SameLine();
    ImGui::Checkbox(Id("uv.tool.mirror").c_str(), &options.mirror);
}

void UvPanel::BuildQuickUnwrap(edit::EditSession& session) {
    ImGui::TextDisabled("%s", T("uv.tool.quick_unwrap"));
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
    for (u32 p = 0; p < 3; ++p) {
        if (p != 0)
            ImGui::SameLine(x + (third + style.ItemSpacing.x) * static_cast<f32>(p));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + third);
        ImGui::TextWrapped("%s", T(kFor[p]));
        ImGui::PopTextWrapPos();
    }
    ImGui::PopStyleColor();
    if (ImGui::SmallButton(T("uv.tool.start_over")))
        AskStartOver();
    (void)session;
}

// ---- The steps ------------------------------------------------------------------------

void UvPanel::Card(u32 step, const char* key, bool warn, const std::string& status, bool& open,
                   const std::function<void()>& body, const std::function<void()>& options) {
    ImGui::PushID(static_cast<int>(step));
    char name[128];
    std::snprintf(name, sizeof(name), "%u %s", step, T(key));
    if (warn)
        ImGui::TextColored(ui::ChromeInk(kWarn), "%s", name);
    else
        ImGui::TextUnformatted(name);
    // The status and the fold, at the right.
    const f32 right = ImGui::GetContentRegionMax().x;
    const f32 statusWidth = ImGui::CalcTextSize(status.c_str()).x;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), right - statusWidth - 22.0f));
    ImGui::TextDisabled("%s", status.c_str());
    ImGui::SameLine(right - 16.0f);
    if (ImGui::SmallButton(open ? "v" : ">"))
        open = !open;
    body();
    if (open) {
        ImGui::Indent();
        options();
        ImGui::Unindent();
    }
    ImGui::Separator();
    ImGui::PopID();
}

void UvPanel::BuildCards(edit::EditSession& session) {
    edit::UvViewOptions& options = session.UvView();
    const edit::UvProblems& problems = edit::CachedProblems(overlay_.Scope(session));
    const Stats& stats = StatsOf(session);
    const auto count = [&](edit::UvCheckRow row) { return problems.Row(row).size(); };
    const auto run = [this](auto command, const char* key, bool needs) { overlay_.Run(command, T(key), needs); };

    // 1 Cut.
    Card(
        1, "uv.card.cut", count(edit::UvCheckRow::Rings) != 0, Say("uv.card.cut.status", static_cast<int>(stats.marks)),
        open_[0],
        [&] {
            if (Flow(T("uv.tool.clear_seam"), true))
                run([](const edit::ElementScope& s) { return edit::MarkSelection(s, false); }, "uv.tool.clear_seam", true);
            if (Flow(T("uv.panel.seams.skeleton"), false))
                run([](const edit::ElementScope& s) { return edit::SeamsFromSkeletonCmd(s); }, "uv.panel.seams.skeleton",
                    false);
            if (Flow(T("uv.panel.seams.shape"), false, ShapeChartsAvailable())) {
                const f32 detail = options.detail;
                run([detail](const edit::ElementScope& s) { return edit::SeamsFromShapeCmd(s, detail); },
                    "uv.panel.seams.shape", false);
            }
            if (Flow(T("uv.tool.by_angle"), false)) {
                const f32 angle = options.seamAngle;
                run([angle](const edit::ElementScope& s) { return edit::SeamsByAngleCmd(s, angle); }, "uv.tool.by_angle",
                    false);
            }
        },
        [&] {
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::SliderFloat("##uv.angle", &options.seamAngle, 10.0f, 120.0f, T("uv.panel.angle"));
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::SliderFloat("##uv.detail", &options.detail, 1.0f, 8.0f, T("uv.panel.seams.detail"));
            if (Flow(T("uv.panel.seams.mirror_marks"), true))
                overlay_.Run([](const edit::ElementScope& s) { return edit::MirrorMarksCmd(s); });
            if (Flow(T("uv.tool.cut_brush"), false))
                edit::ToggleCutBrush(options);
        });

    // 2 Unwrap: the projections, the last one used first.
    Card(
        2, "uv.card.unwrap", count(edit::UvCheckRow::NoMap) != 0, std::string(), open_[1],
        [&] {
            struct Shape {
                u32 arg;
                const char* key;
            };
            static constexpr Shape kShapes[] = {{3, "uv.panel.project.box"},
                                                {0, "uv.panel.project.planar"},
                                                {1, "uv.panel.project.cylinder"},
                                                {2, "uv.panel.project.sphere"},
                                                {edit::kProjectView, "uv.panel.project.view"}};
            bool first = true;
            for (const Shape& s : kShapes) {
                if (!Flow(Id(s.key), first)) {
                    first = false;
                    continue;
                }
                first = false;
                // The projector (§4.1): the shape held open over the faces.
                overlay_.OpenProjector(s.arg);
            }
            // The in-place re-solve beside the projections (§4.3 U1).
            if (Flow(T("uv.tool.resolve"), false))
                overlay_.RunAdjustable(UvOverlay::Adjust::ReSolve);
            VerbTip("uv.tool.resolve.tip", hotkeys::Hotkey::UvResolve);
        },
        [&] {
            const char* axes[] = {T("uv.panel.project.fit"), "X", "Y", "Z"};
            ImGui::SetNextItemWidth(-1.0f);
            i32 axis = options.projectAxis;
            if (ImGui::Combo("##uv.project.axis", &axis, axes, 4))
                options.projectAxis = static_cast<u8>(axis);
            // How Unwrap, Re-solve, Live and the presets flatten (U6).
            ImGui::TextUnformatted(T("uv.panel.method"));
            int method = options.unwrapMethod;
            ImGui::RadioButton(Id("uv.adjust.conformal").c_str(), &method, 0);
            ImGui::SameLine();
            ImGui::RadioButton(Id("uv.adjust.min_stretch").c_str(), &method, 1);
            options.unwrapMethod = static_cast<u8>(method);
        });

    // 3 Straighten.
    const bool bent = count(edit::UvCheckRow::Flipped) != 0 || count(edit::UvCheckRow::Stretched) != 0;
    Card(
        3, "uv.card.straighten", bent,
        stats.stretchWorst > 0.0f ? Say("uv.card.straighten.status", static_cast<f64>(stats.stretchMean),
                                        static_cast<f64>(stats.stretchWorst))
                                  : std::string(),
        open_[2],
        [&] {
            if (Flow(T("uv.tool.relax"), true)) {
                const u32 passes = options.relaxPasses;
                run([passes](const edit::ElementScope& s) { return edit::RelaxCmd(s, passes); }, "uv.tool.relax", true);
            }
            VerbTip("uv.tool.relax.tip", hotkeys::Hotkey::UvRelax);
            if (Flow(T("uv.tool.straighten"), false))
                run([](const edit::ElementScope& s) { return edit::StraightenCmd(s); }, "uv.tool.straighten", true);
            VerbTip("uv.tool.straighten.tip", hotkeys::Hotkey::UvStraighten);
            if (Flow(T("uv.tool.rectangle"), false))
                run([](const edit::ElementScope& s) { return edit::RectangleCmd(s); }, "uv.tool.rectangle", true);
            VerbTip("uv.tool.rectangle.tip", hotkeys::Hotkey::UvRectangle);
            if (Flow(T("uv.tool.pin"), false))
                run([](const edit::ElementScope& s) { return edit::Pin(s); }, "uv.tool.pin", true);
            VerbTip("uv.tool.pin.tip", hotkeys::Hotkey::UvPin);
        },
        [&] {
            i32 passes = static_cast<i32>(options.relaxPasses);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::SliderInt("##uv.passes", &passes, 1, 100, T("uv.panel.unwrap.passes")))
                options.relaxPasses = static_cast<u32>(std::max(1, passes));
            if (Flow(T("uv.tool.unpin_all"), true))
                run([](const edit::ElementScope& s) { return edit::UnpinAll(s); }, "uv.tool.unpin_all", false);
        });

    // 4 Arrange.
    Card(
        4, "uv.card.arrange", false, std::string(), open_[3],
        [&] {
            if (Flow(T("uv.tool.orient"), true))
                run([](const edit::ElementScope& s) { return edit::OrientCmd(s); }, "uv.tool.orient", true);
            VerbTip("uv.tool.orient.tip", hotkeys::Hotkey::UvOrient);
            if (Flow(T("uv.tool.stack_mirrored"), false))
                run([](const edit::ElementScope& s) { return edit::StackMirroredCmd(s); }, "uv.tool.stack_mirrored",
                    true);
            VerbTip("uv.tool.stack_mirrored.tip", hotkeys::Hotkey::UvStackMirrored);
            if (Flow(T("uv.tool.flip_u"), false))
                run([](const edit::ElementScope& s) { return edit::Flip(s, edit::UvAxis::U); }, "uv.tool.flip_u", true);
            if (Flow(T("uv.tool.rotate.cw"), false))
                run([](const edit::ElementScope& s) { return edit::Rotate90(s, true); }, "uv.tool.rotate.cw", true);
        },
        [&] {
            if (Flow(T("uv.tool.flip_v"), true))
                run([](const edit::ElementScope& s) { return edit::Flip(s, edit::UvAxis::V); }, "uv.tool.flip_v", true);
            if (Flow(T("uv.tool.rotate.ccw"), false))
                run([](const edit::ElementScope& s) { return edit::Rotate90(s, false); }, "uv.tool.rotate.ccw", true);
            static constexpr std::pair<const char*, edit::UvAlign> kAlign[] = {
                {"uv.tool.align.left", edit::UvAlign::Left},     {"uv.tool.align.centre_u", edit::UvAlign::CentreU},
                {"uv.tool.align.right", edit::UvAlign::Right},   {"uv.tool.align.top", edit::UvAlign::Top},
                {"uv.tool.align.centre_v", edit::UvAlign::CentreV}, {"uv.tool.align.bottom", edit::UvAlign::Bottom},
            };
            for (usize i = 0; i < std::size(kAlign); ++i) {
                const edit::UvAlign to = kAlign[i].second;
                if (Flow(T(kAlign[i].first), i == 0))
                    run([to](const edit::ElementScope& s) { return edit::Align(s, to); }, kAlign[i].first, true);
            }
        });

    // 5 Pack, with Lock: what a lock protects against is Pack.
    const bool packing = count(edit::UvCheckRow::Overlapping) != 0 || count(edit::UvCheckRow::Outside) != 0;
    if (setDensity_ <= 0.0f && stats.density > 0.0f)
        setDensity_ = stats.density;
    Card(
        5, "uv.card.pack", packing,
        stats.density > 0.0f ? Say("uv.card.pack.status", static_cast<f64>(stats.density)) : std::string(), open_[4],
        [&] {
            if (Flow(T("uv.tool.density"), true)) {
                const u32 r = options.packResolution;
                run([r](const edit::ElementScope& s) { return edit::MatchDensityCmd(s, r); }, "uv.tool.density", true);
            }
            VerbTip("uv.tool.density.tip", hotkeys::Hotkey::UvMatchDensity);
            if (Flow(T("uv.tool.set_density"), false))
                overlay_.RunSetDensity(setDensity_, options.packResolution);
            if (Flow(T("uv.tool.lock"), false))
                run([](const edit::ElementScope& s) { return edit::LockCmd(s); }, "uv.tool.lock", true);
            VerbTip("uv.tool.lock.tip", hotkeys::Hotkey::UvLock);
        },
        [&] {
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::DragFloat("##uv.setdensity", &setDensity_, 1.0f, 1.0f, 100000.0f, T("uv.panel.set_density"));
            static constexpr const char* kScopes[] = {"uv.pack.scope.auto", "uv.pack.scope.selection",
                                                      "uv.pack.scope.everything"};
            i32 scope = static_cast<i32>(options.packScope);
            const char* scopes[] = {T(kScopes[0]), T(kScopes[1]), T(kScopes[2])};
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo("##uv.pack.scope", &scope, scopes, 3))
                options.packScope = static_cast<edit::UvPackScope>(scope);
            ImGui::Checkbox(Id("uv.pack.leave_pinned").c_str(), &options.leavePinned);
            i32 padding = static_cast<i32>(options.padding);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::SliderInt("##uv.padding", &padding, 0, 32, T("uv.panel.layout.padding")))
                options.padding = static_cast<u32>(std::max(0, padding));
            ImGui::Checkbox(Id("uv.panel.layout.rotate").c_str(), &options.rotate);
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
        });

    // 6 Check: every row, zeros too, and the stacks the file laid.
    Card(
        6, "uv.card.check", problems.Problems() != 0,
        problems.Problems() != 0 ? Say("uv.card.check.status", static_cast<int>(problems.Problems())) : std::string(),
        open_[5], [] {},
        [&] {
            for (u32 row = 0; row < edit::kUvCheckRows; ++row) {
                const auto which = static_cast<edit::UvCheckRow>(row);
                const u32 n = static_cast<u32>(problems.Row(which).size());
                ImGui::PushID(static_cast<int>(row) + 100);
                ImGui::TextUnformatted(Say("uv.panel.problem.row", T(kRowKeys[row]), static_cast<int>(n)).c_str());
                if (n != 0) {
                    ImGui::SameLine(ImGui::GetContentRegionMax().x - 110.0f);
                    if (ImGui::SmallButton(T("uv.panel.select")))
                        SelectProblem(which);
                    // A flat colour is laid out on purpose: nothing to fix.
                    if (which != edit::UvCheckRow::FlatColour) {
                        ImGui::SameLine();
                        if (ImGui::SmallButton(T("uv.panel.fix")))
                            Fix(which);
                    }
                }
                ImGui::PopID();
            }
            ImGui::TextDisabled("%s", Say("uv.panel.stacks", static_cast<int>(problems.stacks)).c_str());
        });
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
    if (!ImGui::CollapsingHeader(Id("uv.panel.sets").c_str()))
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
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        if (ImGui::Selectable(label.c_str(), options.set == s) && options.set != s) {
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
    if (Flow(T("uv.panel.set.add"), true))
        AddSet();
    if (Flow(T("uv.panel.set.delete"), false))
        DeleteSet();
    if (Flow(T("uv.panel.occlusion.run"), false, ShapeChartsAvailable()))
        Occlusion();
    i32 padding = static_cast<i32>(options.occlusionPadding);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderInt("##uv.occlusion.padding", &padding, 0, 32, T("uv.panel.layout.padding")))
        options.occlusionPadding = static_cast<u32>(std::max(0, padding));
    ImGui::TextWrapped("%s", T("uv.panel.occlusion.note"));
    // Transfer is Materials' now (§12): the images and the layers it rewrites
    // live there.
    if (ImGui::SmallButton(T("uv.panel.rebake.link"))) {
        materials_.ShowTexturesTab();
        ctx_.app.Edit().SetWorkspace(Workspace::Materials);
    }
    if (!report_.empty())
        ImGui::TextWrapped("%s", report_.c_str());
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
        ImGui::PushTextWrapPos(360.0f);
        ImGui::TextWrapped("%s", question.c_str());
        ImGui::PopTextWrapPos();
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
