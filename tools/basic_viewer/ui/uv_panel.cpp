#include "ui/uv_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_scope.h"
#include "edit/uv_edits.h"
#include "export/uv_charts.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/uv_overlay.h"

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
/// same ("Unwrap" the section and "Unwrap" the button) stay two items.
std::string Id(const char* key) {
    return std::string(T(key)) + "###" + key;
}

/// One line from a catalogue sentence with its numbers, drawn unformatted: a
/// translation is data, never ImGui's format string.
template <class... Args>
void Line(const char* key, Args... args) {
    char text[512];
    std::snprintf(text, sizeof(text), T(key), args...);
    ImGui::TextUnformatted(text);
}

/// A full-width button that runs @p command through the overlay, dim with its
/// tooltip when @p enabled is false.
bool Button(const char* key, bool enabled = true) {
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::Button(Id(key).c_str(), ImVec2(-1.0f, 0.0f));
    ImGui::EndDisabled();
    return pressed && enabled;
}

/// Where a Transfer writes and what its paths are relative to: the folder of
/// the file the document was saved to, else of the model it was opened from
/// when that is on disk. Empty for a document out of storage (§9.3).
std::filesystem::path FolderOf(const edit::EditSession& session, const DocumentState& state) {
    std::error_code error;
    if (!session.SavePath().empty()) {
        const std::filesystem::path folder = session.SavePath().parent_path();
        if (std::filesystem::is_directory(folder, error))
            return folder;
    }
    const std::filesystem::path& model = state.modelPath;
    if (!model.empty() && model.is_absolute() && std::filesystem::is_directory(model.parent_path(), error))
        return model.parent_path();
    return {};
}

} // namespace

UvPanel::UvPanel(UiContext& ctx, UvOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

void UvPanel::Build() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    if (!overlay_.Active() || !session)
        return;
    // The Nodes inspector's frame, as every workspace's panel.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 top = ui::ChromeTop(app);
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - ui::kNodePanelWidth, vp->WorkPos.y + top));
    ImGui::SetNextWindowSize(ImVec2(ui::kNodePanelWidth, vp->WorkSize.y - top));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin(T("ribbon.mode.uv"), nullptr, kFlags)) {
        if (!overlay_.Notice().empty())
            ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.35f, 1.0f), "%s", overlay_.Notice().c_str());
        BuildSets(*session);
        BuildSelection(*session);
        BuildSeams(*session);
        BuildUnwrap(*session);
        BuildLayout(*session);
        BuildOcclusion(*session);
        if (scrollEnd_)
            ImGui::SetScrollY(ImGui::GetScrollMaxY());
    }
    ImGui::End();
}

// ---- Sets (§9) -------------------------------------------------------------------

const edit::UvTransferPlan& UvPanel::Plan(edit::EditSession& session) {
    const edit::UvViewOptions& options = session.UvView();
    const u32 from = options.transferFrom;
    const u32 to = options.set;
    const u32 resolution = options.transferResolution;
    if (planGeneration_ != session.Generation() || planSession_ != session.Serial() || planFrom_ != from ||
        planTo_ != to || planResolution_ != resolution) {
        const Document* doc = ctx_.app.Documents().Active();
        const DocumentState& state = ctx_.app.Documents().ActiveState();
        plan_ = edit::PlanTransfer(session, doc ? doc->provider.get() : nullptr, FolderOf(session, state), from, to,
                                   resolution);
        planGeneration_ = session.Generation();
        planSession_ = session.Serial();
        planFrom_ = from;
        planTo_ = to;
        planResolution_ = resolution;
    }
    return plan_;
}

void UvPanel::AddSet() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    overlay_.Run([&](const edit::ElementScope& scope) -> edit::UvRefusal {
        edit::UvSetEdit edit;
        if (const std::optional<edit::UvSetRefusal> refused = edit::AddUvSet(scope, session->UvView().set, edit))
            return {refused->key, refused->set};
        const u32 active = edit.activeAfter;
        session->Commit(edit::EditStep(std::move(edit)));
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
        session->Commit(edit::EditStep(std::move(edit)));
        session->UvView().set = set > 0 ? set - 1 : 0;
        session->UvPicksToChange().KeepFacesOnly();
        session->RequestRebuild();
        return {};
    });
}

void UvPanel::Transfer() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::UvTransferPlan plan = Plan(*session);
    report_.clear();
    overlay_.Run([&](const edit::ElementScope& scope) -> edit::UvRefusal {
        if (!plan.ok()) {
            const wem::Model& model = session->Document().models[session->ModelIndex()];
            std::string name;
            if (plan.refusalMesh < model.meshes.size())
                name = model.meshes[plan.refusalMesh].name;
            return {plan.refusal, plan.refusalSet, 0, name};
        }
        edit::UvSetEdit edit;
        const edit::UvTransferRun run = edit::RunTransfer(scope, plan, session->UvView().padding, edit);
        if (!run.ok())
            return {run.refusal, 0, 0, run.path};
        session->Commit(edit::EditStep(std::move(edit)));
        char line[256];
        std::snprintf(line, sizeof(line), T("edit.uv.transfer.report"), static_cast<int>(run.images));
        report_ = line;
        if (run.report.twiceDiffering != 0) {
            std::snprintf(line, sizeof(line), T("edit.uv.transfer.report.twice"),
                          static_cast<int>(run.report.twiceDiffering));
            report_ += std::string(" ") + line;
        }
        if (run.report.unmappedFaces != 0) {
            std::snprintf(line, sizeof(line), T("edit.uv.transfer.report.unmapped"),
                          static_cast<int>(run.report.unmappedFaces));
            report_ += std::string(" ") + line;
        }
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
        char line[256];
        std::snprintf(line, sizeof(line), T("uv.panel.occlusion.done"), static_cast<int>(coverage * 100.0f + 0.5f));
        report_ = line;
    }
}

void UvPanel::BuildSets(edit::EditSession& session) {
    if (!ImGui::CollapsingHeader(Id("uv.panel.sets").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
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
        char label[256];
        std::snprintf(label, sizeof(label), T("uv.panel.set.row"), static_cast<int>(s), static_cast<int>(readers.size()),
                      static_cast<int>(materials.size()));
        const bool authoring = s >= exported;
        if (authoring)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        char id[32];
        std::snprintf(id, sizeof(id), "##uvsetrow%u", s);
        if (ImGui::Selectable((std::string(label) + id).c_str(), options.set == s) && options.set != s) {
            options.set = s;
            session.UvPicksToChange().KeepFacesOnly();
            session.RequestRebuild();
        }
        if (authoring) {
            ImGui::PopStyleColor();
            char tip[256];
            std::snprintf(tip, sizeof(tip), T("uv.window.set.authoring"), T(edit::ProfileNameKey(session.Profile())));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tip);
        }
    }
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (ImGui::Button(Id("uv.panel.set.add").c_str(), ImVec2(half, 0.0f)))
        AddSet();
    ImGui::SameLine();
    if (ImGui::Button(Id("uv.panel.set.delete").c_str(), ImVec2(half, 0.0f)))
        DeleteSet();
    if (Button("uv.panel.set.clear"))
        overlay_.Run([](const edit::ElementScope& s) { return edit::ClearSetCmd(s); });
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("uv.panel.set.clear.tip"));

    // Transfer (§9.3): From, Resolution, the list, the button dim with why.
    ImGui::SeparatorText(T("uv.panel.transfer"));
    std::vector<std::string> fromLabels;
    for (u32 s = 0; s < sets; ++s)
        fromLabels.push_back(std::to_string(s));
    if (options.transferFrom >= sets)
        options.transferFrom = 0;
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo(T("uv.panel.transfer.from"), fromLabels[options.transferFrom].c_str())) {
        for (u32 s = 0; s < sets; ++s)
            if (s != options.set && ImGui::Selectable(fromLabels[s].c_str(), options.transferFrom == s))
                options.transferFrom = s;
        ImGui::EndCombo();
    }
    static constexpr u32 kSizes[] = {0, 512, 1024, 2048, 4096};
    char current[32];
    if (options.transferResolution == 0)
        std::snprintf(current, sizeof(current), "%s", T("uv.panel.transfer.own"));
    else
        std::snprintf(current, sizeof(current), "%u", options.transferResolution);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo(T("uv.panel.transfer.resolution"), current)) {
        for (const u32 size : kSizes) {
            char text[32];
            if (size == 0)
                std::snprintf(text, sizeof(text), "%s", T("uv.panel.transfer.own"));
            else
                std::snprintf(text, sizeof(text), "%u", size);
            if (ImGui::Selectable(text, options.transferResolution == size))
                options.transferResolution = size;
        }
        ImGui::EndCombo();
    }
    const edit::UvTransferPlan& plan = Plan(session);
    for (const edit::UvTransferImage& image : plan.images)
        if (image.texture < document.textures.size())
            ImGui::BulletText("%s", document.textures[image.texture].path.c_str());
    for (const edit::UvTransferSkip& skip : plan.skipped)
        if (skip.texture < document.textures.size())
            ImGui::TextDisabled("%s: %s", document.textures[skip.texture].path.c_str(), T(skip.key));
    if (!plan.ok()) {
        // Each refusal key takes one placeholder: the mesh for `no_set`, the
        // set for `strip` and `tiling`, nothing for the rest.
        char why[512];
        if (plan.refusalMesh != wem::kInvalidIndex && plan.refusalMesh < model.meshes.size())
            std::snprintf(why, sizeof(why), T(plan.refusal), model.meshes[plan.refusalMesh].name.c_str());
        else
            std::snprintf(why, sizeof(why), T(plan.refusal), static_cast<int>(plan.refusalSet));
        ImGui::TextWrapped("%s", why);
    }
    if (Button("uv.panel.transfer.run", plan.ok()))
        Transfer();
    if (!report_.empty())
        ImGui::TextWrapped("%s", report_.c_str());
}

// ---- Selection (§10.4) --------------------------------------------------------------

void UvPanel::BuildSelection(edit::EditSession& session) {
    if (!ImGui::CollapsingHeader(Id("uv.panel.selection").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    const edit::ElementScope scope = overlay_.Scope(session);
    const edit::UvViewOptions& options = session.UvView();
    u32 elements = 0;
    u32 faces = 0;
    u32 freeIslands = 0;
    u32 lockedIslands = 0;
    u32 pinned = 0;
    f32 worst = 0.0f;
    f64 sum = 0.0;
    u32 counted = 0;
    f64 density = 0.0;
    u32 densityCount = 0;
    const u32 resolution = options.packResolution != 0 ? options.packResolution : 1024;
    for (const u32 m : edit::UvMeshes(scope)) {
        const edit::UvSelection* picks = session.UvPicks().Find(m);
        const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m);
        const edit::PreparedMesh* prepared = scope.views.Of(m);
        if (!picks || !target || !prepared)
            continue;
        const wem::Mesh& view = prepared->View(session.Document().models[session.ModelIndex()], m);
        elements += static_cast<u32>(picks->At(options.level).Count());
        // The islands the selection reaches, whatever the level.
        std::set<u32> islands;
        for (const u32 f : picks->faces.Items())
            islands.insert(target->islands.islandOf(f));
        for (const u32 h : picks->corners.Items())
            if (h < target->islands.wedgeOfCorner.size() && target->islands.wedgeOfCorner[h] != wem::kInvalidIndex)
                islands.insert(target->islands.wedgeIsland[target->islands.wedgeOfCorner[h]]);
        const std::vector<f32> stretch = islands.empty() ? std::vector<f32>{} : uv::FaceStretch(view, target->islands, options.set);
        const std::span<const u8> pins = view.attributes.get<const u8>(geom::names::uvPin(options.set), geom::Domain::Halfedge);
        for (const u32 island : islands) {
            if (island == wem::kInvalidIndex)
                continue;
            (uv::IslandIsFree(view, target->islands, island, options.set) ? freeIslands : lockedIslands) += 1;
            const f32 d = uv::TexelDensity(view, target->islands, island, options.set, resolution);
            if (d > 0.0f) {
                density += d;
                ++densityCount;
            }
            for (const u32 f : target->islands.facesOf(island)) {
                ++faces;
                if (f < stretch.size()) {
                    sum += stretch[f];
                    worst = std::max(worst, stretch[f]);
                    ++counted;
                }
                for (const geom::HalfedgeId h : view.topology().fh(geom::FaceId(f)))
                    pinned += h.index() < pins.size() && pins[h.index()] != 0 ? 1 : 0;
            }
        }
    }
    Line("uv.panel.selection.count", static_cast<int>(elements));
    if (faces != 0) {
        Line("uv.panel.selection.faces", static_cast<int>(faces));
        if (densityCount != 0)
            Line("uv.panel.selection.density", density / densityCount);
        if (counted != 0)
            Line("uv.panel.selection.stretch", sum / counted, static_cast<f64>(worst));
        Line("uv.panel.selection.free", static_cast<int>(freeIslands), static_cast<int>(lockedIslands));
        Line("uv.panel.selection.pins", static_cast<int>(pinned));
    }
}

// ---- Seams, Unwrap, Layout, Occlusion (§10.4) ---------------------------------------

void UvPanel::BuildSeams(edit::EditSession& session) {
    if (!ImGui::CollapsingHeader(Id("uv.panel.seams").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    edit::UvViewOptions& options = session.UvView();
    ImGui::Checkbox(Id("uv.panel.seams.mirror").c_str(), &options.mirror);
    if (Button("uv.panel.seams.skeleton"))
        overlay_.Run([](const edit::ElementScope& s) { return edit::SeamsFromSkeletonCmd(s); });
    const bool shape = ShapeChartsAvailable();
    if (Button("uv.panel.seams.shape", shape)) {
        const f32 detail = options.detail;
        overlay_.Run([detail](const edit::ElementScope& s) { return edit::SeamsFromShapeCmd(s, detail); });
    }
    if (!shape && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("edit.uv.seams.from_shape.unavailable"));
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::SliderFloat("##uv.detail", &options.detail, 1.0f, 8.0f, T("uv.panel.seams.detail"));
    if (Button("uv.panel.seams.mirror_marks"))
        overlay_.Run([](const edit::ElementScope& s) { return edit::MirrorMarksCmd(s); });
}

void UvPanel::BuildUnwrap(edit::EditSession& session) {
    if (!ImGui::CollapsingHeader(Id("uv.panel.unwrap").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    edit::UvViewOptions& options = session.UvView();
    ImGui::Checkbox(Id("uv.window.live").c_str(), &options.live);
    if (Button("uv.panel.unwrap.run"))
        overlay_.Run([](const edit::ElementScope& s) { return edit::Unwrap(s); });
    i32 passes = static_cast<i32>(options.relaxPasses);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderInt("##uv.passes", &passes, 1, 100, T("uv.panel.unwrap.passes")))
        options.relaxPasses = static_cast<u32>(std::max(1, passes));
    if (Button("uv.panel.unwrap.relax")) {
        const u32 n = options.relaxPasses;
        overlay_.Run([n](const edit::ElementScope& s) { return edit::RelaxCmd(s, n); });
    }
    const char* shapes[] = {T("uv.panel.project.planar"), T("uv.panel.project.cylinder"), T("uv.panel.project.sphere")};
    const char* axes[] = {T("uv.panel.project.fit"), "X", "Y", "Z"};
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::Combo("##uv.project.shape", &projectShape_, shapes, 3);
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::Combo("##uv.project.axis", &projectAxis_, axes, 4);
    if (Button("uv.panel.unwrap.project")) {
        const auto shape = static_cast<uv::ProjectShape>(projectShape_);
        const auto axis = static_cast<edit::UvProjectAxis>(projectAxis_);
        overlay_.Run([shape, axis](const edit::ElementScope& s) {
            return edit::ProjectCmd(s, shape, edit::ProjectFrameOf(s, shape, axis));
        });
    }
    if (Button("uv.panel.unwrap.straighten"))
        overlay_.Run([](const edit::ElementScope& s) { return edit::StraightenCmd(s); });
    if (Button("uv.panel.unwrap.rectangle"))
        overlay_.Run([](const edit::ElementScope& s) { return edit::RectangleCmd(s); });
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (ImGui::Button(Id("uv.panel.unwrap.pin").c_str(), ImVec2(half, 0.0f)))
        overlay_.Run([](const edit::ElementScope& s) { return edit::Pin(s); });
    ImGui::SameLine();
    if (ImGui::Button(Id("uv.panel.unwrap.unpin_all").c_str(), ImVec2(half, 0.0f)))
        overlay_.Run([](const edit::ElementScope& s) { return edit::UnpinAll(s); });
}

void UvPanel::BuildLayout(edit::EditSession& session) {
    if (!ImGui::CollapsingHeader(Id("uv.panel.layout").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    edit::UvViewOptions& options = session.UvView();
    // An island left in the staging strip exports there (the plan's P7): the
    // writers change nothing, so the count is where it is seen.
    {
        const edit::ElementScope scope = overlay_.Scope(session);
        u32 outside = 0;
        for (const u32 m : edit::UvMeshes(scope)) {
            const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m);
            if (!target)
                continue;
            std::vector<u8> out(target->islands.count, 0);
            for (u32 w = 0; w < target->wedgeUv.size(); ++w) {
                const Vector2f p = target->wedgeUv[w];
                const u32 island = w < target->islands.wedgeIsland.size() ? target->islands.wedgeIsland[w] : ~0u;
                if (island < out.size() && (p.x < -1e-3f || p.y < -1e-3f || p.x > 1.001f || p.y > 1.001f))
                    out[island] = 1;
            }
            for (const u8 o : out)
                outside += o;
        }
        if (outside != 0)
            Line("edit.uv.layout.outside", static_cast<int>(outside));
    }
    // Flip, turn and align, on the selection's bounds (§7.1).
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        const f32 half = (ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) * 0.5f;
        const f32 third = (ImGui::GetContentRegionAvail().x - style.ItemSpacing.x * 2.0f) / 3.0f;
        const auto run = [this](auto command) { overlay_.Run(command); };
        if (ImGui::Button(Id("uv.tool.flip_u").c_str(), ImVec2(half, 0.0f)))
            run([](const edit::ElementScope& s) { return edit::Flip(s, edit::UvAxis::U); });
        ImGui::SameLine();
        if (ImGui::Button(Id("uv.tool.flip_v").c_str(), ImVec2(half, 0.0f)))
            run([](const edit::ElementScope& s) { return edit::Flip(s, edit::UvAxis::V); });
        if (ImGui::Button(Id("uv.tool.rotate.ccw").c_str(), ImVec2(half, 0.0f)))
            run([](const edit::ElementScope& s) { return edit::Rotate90(s, false); });
        ImGui::SameLine();
        if (ImGui::Button(Id("uv.tool.rotate.cw").c_str(), ImVec2(half, 0.0f)))
            run([](const edit::ElementScope& s) { return edit::Rotate90(s, true); });
        // Laid out as they align: left, across, right; then top, up and down, bottom.
        static constexpr std::pair<const char*, edit::UvAlign> kAlign[] = {
            {"uv.tool.align.left", edit::UvAlign::Left},     {"uv.tool.align.centre_u", edit::UvAlign::CentreU},
            {"uv.tool.align.right", edit::UvAlign::Right},   {"uv.tool.align.top", edit::UvAlign::Top},
            {"uv.tool.align.centre_v", edit::UvAlign::CentreV}, {"uv.tool.align.bottom", edit::UvAlign::Bottom},
        };
        for (usize i = 0; i < std::size(kAlign); ++i) {
            if (i % 3 != 0)
                ImGui::SameLine();
            const edit::UvAlign to = kAlign[i].second;
            if (ImGui::Button(Id(kAlign[i].first).c_str(), ImVec2(third, 0.0f)))
                run([to](const edit::ElementScope& s) { return edit::Align(s, to); });
        }
    }
    if (Button("uv.panel.layout.free"))
        overlay_.Run([](const edit::ElementScope& s) { return edit::FreeLock(s); });
    if (Button("uv.panel.layout.stack"))
        overlay_.Run([](const edit::ElementScope& s) { return edit::StackCmd(s); });
    if (Button("uv.panel.layout.density")) {
        const u32 r = options.packResolution;
        overlay_.Run([r](const edit::ElementScope& s) { return edit::MatchDensityCmd(s, r); });
    }
    i32 padding = static_cast<i32>(options.padding);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderInt("##uv.padding", &padding, 0, 32, T("uv.panel.layout.padding")))
        options.padding = static_cast<u32>(std::max(0, padding));
    ImGui::Checkbox(Id("uv.panel.layout.rotate").c_str(), &options.rotate);
    if (Button("uv.panel.layout.pack")) {
        uv::PackOptions pack;
        pack.resolution = options.packResolution != 0 ? options.packResolution : 1024;
        pack.padding = options.padding;
        pack.rotate = options.rotate;
        overlay_.Run([pack](const edit::ElementScope& s) { return edit::PackCmd(s, pack); });
    }
}

void UvPanel::BuildOcclusion(edit::EditSession& session) {
    if (!ImGui::CollapsingHeader(Id("uv.panel.occlusion").c_str()))
        return;
    edit::UvViewOptions& options = session.UvView();
    i32 padding = static_cast<i32>(options.occlusionPadding);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderInt("##uv.occlusion.padding", &padding, 0, 32, T("uv.panel.layout.padding")))
        options.occlusionPadding = static_cast<u32>(std::max(0, padding));
    if (Button("uv.panel.occlusion.run", ShapeChartsAvailable()))
        Occlusion();
    // It does not touch the material: that is the Materials workspace's form.
    ImGui::TextWrapped("%s", T("uv.panel.occlusion.note"));
}

} // namespace whiteout::flakes
