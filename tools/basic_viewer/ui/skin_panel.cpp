#include "ui/skin_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/skin_view.h"
#include "localization.h"
#include "renderer/core/weight_colour.h"
#include "ui/skin_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include "imgui_ribbon.h"

#include <imgui.h>

#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/skinning/generate.h>

#include <algorithm>
#include <string>
#include <vector>

#include <cstdio>
#include <cstring>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
namespace core = renderer::core;
namespace skinning = ::whiteout::models::wem::skinning;

namespace {

const char* T(const char* key) {
    return i18n::tr(key);
}

/// A packed `WeightColour`, r | g<<8 | b<<16, as ImGui reads a colour. The
/// colour is the overlay's (`SkinOverlay::WeightColourOf`): the views colour a
/// bone by the RENDERER's numbering, which is not the document's.
ImU32 SwatchOf(u32 packed) {
    return IM_COL32(packed & 0xFFu, (packed >> 8) & 0xFFu, (packed >> 16) & 0xFFu, 255);
}

/// A row is shown when it can take weight: a Bone, or a node some vertex
/// already names (§5.2).
bool TakesWeight(const wem::Model& model, u32 node, std::span<const u32> pointsPerBone) {
    if (node < model.nodes.nodes.size() && model.nodes.nodes[node].kind == wem::NodeKind::Bone)
        return true;
    return node < pointsPerBone.size() && pointsPerBone[node] != 0;
}

} // namespace

void SkinPanel::SelectForShot(u32 mesh, std::vector<u32> vertices) {
    overlay_.SelectVertices(mesh, vertices);
}

void SkinPanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Skin || !session)
        return;

    // The Nodes inspector's frame, exactly: no two panels are ever up together.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 top = ui::ChromeTop(app);
    ImGui::SetNextWindowPos(
        ImVec2(vp->WorkPos.x + vp->WorkSize.x - ui::kNodePanelWidth, vp->WorkPos.y + top));
    ImGui::SetNextWindowSize(ImVec2(ui::kNodePanelWidth, vp->WorkSize.y - top));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin(T("ribbon.mode.skin"), nullptr, kFlags)) {
        BuildBones();
        BuildWeights();
        // The tool's own settings sit under the table it works with, and only
        // while that tool is up: they are what a drag DOES (§2.3).
        BuildBrush();
        BuildEnvelope();
        BuildMirror();
        BuildTransfer();
        BuildStatus();
        BuildProblems();
        BuildStress();
        BuildClassic();
    }
    ImGui::End();
}

// ---- The bone list (§5.2) ------------------------------------------------------

void SkinPanel::BuildBones() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const std::span<const u32> counts = overlay_.Frame().pointsPerBone;

    ImGui::SeparatorText(T("skin.panel.bones"));
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##bonefilter", T("skin.panel.filter"), filter_, sizeof(filter_));

    // The shots have no pointer: the row they name becomes the primary here.
    if (shotBone_ != ~0u) {
        session->SetPrimaryBone(shotBone_);
        shotBone_ = ~0u;
    }

    u32 shown = 0;
    const f32 rowHeight = ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginChild("##bones", ImVec2(0.0f, rowHeight * 9.0f), ImGuiChildFlags_Borders)) {
        for (u32 n = 0; n < model.nodes.nodes.size(); ++n) {
            if (!TakesWeight(model, n, counts))
                continue;
            const std::string& name = model.nodes.nodes[n].name;
            if (filter_[0] != '\0' && name.find(filter_) == std::string::npos)
                continue;
            ++shown;
            ImGui::PushID(static_cast<i32>(n));
            // The swatch is `WeightColour`'s, the same function the overlay's
            // slot table is filled from, so the view and the list agree (§4.2).
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const f32 side = ImGui::GetTextLineHeight() * 0.72f;
            const f32 pad = (ImGui::GetTextLineHeight() - side) * 0.5f;
            ImGui::GetWindowDrawList()->AddRectFilled(
                ImVec2(at.x, at.y + pad), ImVec2(at.x + side, at.y + pad + side),
                SwatchOf(overlay_.WeightColourOf(n)), 2.0f);
            ImGui::Dummy(ImVec2(side + ImGui::GetStyle().ItemInnerSpacing.x, 0.0f));
            ImGui::SameLine();
            const bool primary = session->PrimaryBone() == n;
            if (ImGui::Selectable(name.empty() ? "##unnamed" : name.c_str(), primary,
                                  ImGuiSelectableFlags_AllowOverlap))
                session->SetPrimaryBone(n);
            // The count on the right: how many points it moves, and before it
            // the lock (§5.2). A locked bone's weight never moves, whatever a
            // command asks of it, so it is on the row the command names.
            const u32 points = n < counts.size() ? counts[n] : 0;
            char right[32];
            std::snprintf(right, sizeof(right), "%u", points);
            const f32 width = ImGui::CalcTextSize(right).x;
            const bool locked = model.nodes.nodes[n].skin.locked;
            const char* lock = T(locked ? "skin.panel.locked" : "skin.panel.unlocked");
            const f32 lockWidth = ImGui::CalcTextSize(lock).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - width - lockWidth -
                            ImGui::GetStyle().ItemSpacing.x);
            if (ImGui::SmallButton(lock))
                overlay_.ToggleBoneLock(n);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("skin.panel.lock.tip"));
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - width);
            if (points == 0)
                ImGui::TextDisabled("%s", right);
            else
                ImGui::TextUnformatted(right);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if (shown == 0)
        ImGui::TextDisabled("%s", T("skin.panel.empty"));
}

// ---- The weight table (§5.3) ---------------------------------------------------

void SkinPanel::BuildWeights() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const edit::SkinSelection& picks = session->SkinPicks();

    ImGui::SeparatorText(T("skin.panel.weights"));
    if (picks.Empty()) {
        // With nothing selected the table is one sentence (§5.3).
        ImGui::TextDisabled("%s", T("skin.panel.noselection"));
        return;
    }
    const std::span<const wem::skinning::PointTable> points = session->AllPoints();
    ImGui::TextDisabled(T("skin.panel.selected"),
                        static_cast<u32>(edit::SelectedPointCount(picks, points)),
                        picks.MeshCount());

    // A row per BONE: a whole-model selection names every bone of the rig, and
    // an unbounded list would push Problems, the stress rows and the Classic
    // section off the panel where nothing can reach them (§5.1). The table gets
    // a third of what is left and scrolls inside it.
    const f32 tableHeight = std::max(ImGui::GetContentRegionAvail().y * 0.34f,
                                     ImGui::GetTextLineHeightWithSpacing() * 4.0f);

    // The scope half of every row's check, asked once (§6.2).
    edit::SkinOpRequest scope;
    scope.op = edit::SkinOp::Set;
    const u32 writable = edit::WritableSkinPoints(model, picks, points, scope);

    std::vector<edit::SkinWeightRow> rows =
        edit::SkinWeightRows(model, picks, overlay_.Frame().written, points);
    // The bone an open drag holds keeps its row even at 0: the drag empties it,
    // and a row that vanished under the pointer would never report its release.
    const u32 dragged = overlay_.WeightGestureBone();
    if (dragged != wem::kInvalidNode &&
        std::none_of(rows.begin(), rows.end(),
                     [dragged](const edit::SkinWeightRow& row) { return row.node == dragged; })) {
        edit::SkinWeightRow row;
        row.node = dragged;
        rows.push_back(row);
    }
    if (rows.empty()) {
        ImGui::TextDisabled("%s", T("skin.panel.noweights"));
        return;
    }
    ImGui::BeginChild("##skin.weights", ImVec2(0.0f, tableHeight), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoSavedSettings);
    for (const edit::SkinWeightRow& row : rows) {
        ImGui::PushID(static_cast<i32>(row.node));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const f32 side = ImGui::GetTextLineHeight() * 0.72f;
        const f32 pad = (ImGui::GetTextLineHeight() - side) * 0.5f;
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, at.y + pad),
                                                  ImVec2(at.x + side, at.y + pad + side),
                                                  SwatchOf(overlay_.WeightColourOf(row.node)), 2.0f);
        ImGui::Dummy(ImVec2(side + ImGui::GetStyle().ItemInnerSpacing.x, 0.0f));
        ImGui::SameLine();
        const char* name = row.node < model.nodes.nodes.size()
                               ? model.nodes.nodes[row.node].name.c_str()
                               : "";
        ImGui::TextUnformatted(name);
        ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.45f);
        // The value, or "mixed" where the selected points disagree, with the
        // range in the tooltip rather than as a second bar (§5.3).
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
        char label[64];
        if (row.mixed)
            std::snprintf(label, sizeof(label), "%s", T("skin.panel.mixed"));
        else if (row.differs)
            std::snprintf(label, sizeof(label), T("skin.panel.changed"),
                          static_cast<double>(row.value), static_cast<double>(row.written));
        else
            std::snprintf(label, sizeof(label), "%.2f", static_cast<double>(row.value));
        f32 value = row.value;

        // Editable, as Node's forms are: the drag writes the document every
        // frame and shows it through the live skin, and the release commits one
        // entry (§5.3, §13.1). A bone the algebra may not write is read-only
        // rather than a slider that moves and does nothing.
        edit::SkinOpRequest probe;
        probe.op = edit::SkinOp::Set;
        probe.bone = row.node;
        probe.value = value;
        // The BONE half only: the scope half is the same answer for every row
        // and walks every selected vertex of every mesh, so asking it once per
        // row per frame would cost twenty walks a frame for nothing.
        const edit::SkinRefusal refusal = overlay_.CanRunOnBone(probe);
        const bool ok = refusal == edit::SkinRefusal::None && writable > 0;
        ImGui::BeginDisabled(!ok);
        const bool moved = ImGui::SliderFloat("##weight", &value, 0.0f, 1.0f, label);
        if (ImGui::IsItemActivated())
            overlay_.BeginWeightGesture();
        if (moved && ok)
            overlay_.WriteWeight(row.node, value);
        if (ImGui::IsItemDeactivated())
            overlay_.EndWeightGesture();
        ImGui::EndDisabled();
        if (!ok && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", T(edit::SkinRefusalKey(
                                       refusal != edit::SkinRefusal::None
                                           ? refusal
                                           : edit::SkinRefusal::AllLocked)));
        }
        if (ImGui::IsItemHovered()) {
            if (row.mixed)
                ImGui::SetTooltip(T("skin.panel.range"), static_cast<double>(row.low),
                                  static_cast<double>(row.high), row.points);
            else if (row.differs)
                ImGui::SetTooltip(T("skin.panel.written"), static_cast<double>(row.written));
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void SkinPanel::BuildStatus() {
    // How the last Heat or Geodesic run ended (§8.1): a cancelled or refused
    // run wrote nothing, and this line is the only place that says so.
    using Outcome = SkinOverlay::GenerateStatus::Outcome;
    const SkinOverlay::GenerateStatus& run = overlay_.LastGenerate();
    const char* method = T(run.method == edit::SkinGenerator::Heat ? "skin.generate.heat"
                                                                   : "skin.generate.geodesic");
    switch (run.outcome) {
    case Outcome::Written:
        ImGui::TextDisabled(T("skin.generate.done"), method, run.seconds, run.unreached);
        break;
    case Outcome::Cancelled:
        ImGui::TextDisabled(T("skin.generate.cancelled"), method);
        break;
    case Outcome::Stale:
        ImGui::TextDisabled(T("skin.generate.stale"), method);
        break;
    case Outcome::Failed:
        ImGui::TextDisabled(T("skin.generate.failed"), method);
        break;
    case Outcome::None:
        break;
    }

    const wem::skinning::SkinResult& result = overlay_.LastResult();
    if (result.changed == 0 && result.locked == 0 && result.refused == 0)
        return;
    // What the last command did, in the panel rather than in a toast: a count
    // of refused points is the one way §6.1's last case is ever seen.
    ImGui::TextDisabled(T("skin.status"), result.changed, result.locked, result.refused);
}

// ---- The brush (§7.1) ----------------------------------------------------------

void SkinPanel::BuildBrush() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->SkinTools().tool != edit::SkinTool::Paint)
        return;
    edit::BrushState& brush = session->SkinTools().brush;
    ImGui::SeparatorText(T("skin.brush"));

    if (session->PrimaryBone() == wem::kInvalidNode &&
        brush.mode != edit::BrushMode::Select) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.35f, 1.0f));
        ImGui::TextWrapped("%s", T("skin.brush.nobone"));
        ImGui::PopStyleColor();
    }

    const f32 field = ImGui::GetFontSize() * 7.0f;
    const char* modes[] = {T("skin.brush.mode.add"),     T("skin.brush.mode.subtract"),
                           T("skin.brush.mode.set"),     T("skin.brush.mode.smooth"),
                           T("skin.brush.mode.sharpen"), T("skin.brush.mode.select")};
    i32 mode = static_cast<i32>(brush.mode);
    ImGui::SetNextItemWidth(field);
    if (ImGui::Combo(T("skin.brush.mode"), &mode, modes, IM_ARRAYSIZE(modes)))
        brush.mode = static_cast<edit::BrushMode>(mode);

    ImGui::SetNextItemWidth(field);
    ImGui::DragFloat(T("skin.brush.radius"), &brush.radiusPixels, 0.5f, 2.0f, 400.0f, "%.0f px");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.brush.radius.tip"));
    ImGui::SetNextItemWidth(field);
    ImGui::SliderFloat(T("skin.brush.strength"), &brush.strength, 0.0f, 1.0f, "%.2f");
    if (brush.mode == edit::BrushMode::Set) {
        ImGui::SetNextItemWidth(field);
        ImGui::SliderFloat(T("skin.brush.target"), &brush.target, 0.0f, 1.0f, "%.2f");
    }

    const char* falloffs[] = {T("skin.brush.falloff.smooth"), T("skin.brush.falloff.linear"),
                              T("skin.brush.falloff.constant")};
    i32 falloff = static_cast<i32>(brush.falloff);
    ImGui::SetNextItemWidth(field);
    if (ImGui::Combo(T("skin.brush.falloff"), &falloff, falloffs, IM_ARRAYSIZE(falloffs)))
        brush.falloff = static_cast<edit::BrushFalloff>(falloff);

    const char* footprints[] = {T("skin.brush.footprint.connected"),
                                T("skin.brush.footprint.through")};
    i32 footprint = static_cast<i32>(brush.footprint);
    ImGui::SetNextItemWidth(field);
    if (ImGui::Combo(T("skin.brush.footprint"), &footprint, footprints, IM_ARRAYSIZE(footprints)))
        brush.footprint = static_cast<edit::BrushFootprint>(footprint);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.brush.footprint.tip"));

    ImGui::Checkbox(T("skin.brush.frontfaces"), &brush.frontFacesOnly);
    ImGui::Checkbox(T("skin.brush.symmetry"), &brush.symmetry);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.brush.symmetry.tip"));
    ImGui::Checkbox(T("skin.brush.limit"), &brush.limit);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.brush.limit.tip"));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T("skin.brush.keys"));
    ImGui::PopStyleColor();
}

// ---- The envelope (§8.2) ---------------------------------------------------------

void SkinPanel::BuildEnvelope() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->SkinTools().tool != edit::SkinTool::Envelopes)
        return;
    ImGui::SeparatorText(T("skin.envelope"));
    const u32 bone = session->PrimaryBone();
    if (bone == wem::kInvalidNode) {
        ImGui::TextDisabled("%s", T("skin.envelope.nobone"));
        return;
    }
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    if (bone >= mdl.nodes.size())
        return;
    if (mdl.nodes.nodes[bone].kind != wem::NodeKind::Bone) {
        // An envelope is a capsule around a bone's SEGMENT (§8.2), and only a
        // Bone has one. A helper that carries weight -- which Warcraft III
        // models do have -- has no segment to wrap, so the section says so
        // instead of showing four zeros no drag could move.
        ImGui::TextDisabled("%s", T("skin.envelope.notabone"));
        return;
    }
    wem::Envelope envelope = overlay_.PrimaryEnvelope();
    const bool saved = mdl.nodes.nodes[bone].skin.envelope.has_value();
    if (saved) {
        ImGui::TextDisabled("%s", T("skin.envelope.saved"));
    } else if (!(envelope.outerStart > 0.0f) && !(envelope.outerEnd > 0.0f)) {
        // A measured envelope of no radius is not a bug and not nothing to
        // say: no point of the model is nearer to this bone than to any
        // other, so there was nothing to measure. A leaf at the origin -- a
        // Warcraft III root often is one -- is the common case. The fields
        // stay live, because typing a radius is exactly what is left to do.
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.35f, 1.0f));
        ImGui::TextWrapped("%s", T("skin.envelope.nothing"));
        ImGui::PopStyleColor();
    }

    const f32 field = ImGui::GetFontSize() * 6.0f;
    bool moved = false;
    // The label is translated and the id is not: two rows of Inner and Outer
    // would otherwise be one widget each.
    const auto radius = [&](const char* key, const char* id, f32& value) {
        char label[96];
        std::snprintf(label, sizeof(label), "%s##%s", T(key), id);
        ImGui::SetNextItemWidth(field);
        if (ImGui::DragFloat(label, &value, 0.01f, 0.0f, 0.0f, "%.3f"))
            moved = true;
    };
    ImGui::TextUnformatted(T("skin.envelope.start"));
    radius("skin.envelope.inner", "is", envelope.innerStart);
    ImGui::SameLine();
    radius("skin.envelope.outer", "os", envelope.outerStart);
    ImGui::TextUnformatted(T("skin.envelope.end"));
    radius("skin.envelope.inner", "ie", envelope.innerEnd);
    ImGui::SameLine();
    radius("skin.envelope.outer", "oe", envelope.outerEnd);

    const char* falloffs[] = {T("skin.envelope.falloff.hard"), T("skin.envelope.falloff.linear"),
                              T("skin.envelope.falloff.smooth"),
                              T("skin.envelope.falloff.gaussian")};
    i32 falloff = static_cast<i32>(envelope.falloff);
    ImGui::SetNextItemWidth(field * 1.6f);
    if (ImGui::Combo(T("skin.envelope.falloff"), &falloff, falloffs, IM_ARRAYSIZE(falloffs))) {
        envelope.falloff = static_cast<wem::EnvelopeFalloff>(falloff);
        moved = true;
    }
    // A typed value is one entry, exactly as a handle's release is (§8.2).
    if (moved)
        overlay_.SetEnvelope(envelope);

    ImGui::TextUnformatted(T("skin.envelope.preset"));
    struct Preset {
        const char* key;
        skinning::EnvelopePreset value;
    };
    static constexpr Preset kPresets[3] = {
        {"skin.envelope.preset.mechanical", skinning::EnvelopePreset::Mechanical},
        {"skin.envelope.preset.organic", skinning::EnvelopePreset::Organic},
        {"skin.envelope.preset.hybrid", skinning::EnvelopePreset::Hybrid}};
    for (const Preset& preset : kPresets) {
        if (ImGui::Button(T(preset.key)))
            overlay_.ApplyEnvelopePreset(preset.value);
        ImGui::SameLine();
    }
    ImGui::NewLine();

    if (ImGui::Button(T("skin.envelope.apply")))
        overlay_.ApplyEnvelopeWeights();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.envelope.apply.tip"));
    ImGui::SameLine();
    ImGui::BeginDisabled(!overlay_.EnvelopePreviewing());
    if (ImGui::Button(T("skin.envelope.cancel")))
        overlay_.CancelEnvelopePreview();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!saved);
    if (ImGui::Button(T("skin.envelope.clear")))
        overlay_.ClearEnvelope();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("skin.envelope.clear.tip"));
    if (overlay_.EnvelopePreviewing()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", T("skin.envelope.preview"));
        ImGui::PopStyleColor();
    }
}

// ---- Mirror (§7.5) ---------------------------------------------------------------

void SkinPanel::BuildMirror() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::SkinToolState& tools = session->SkinTools();
    ImGui::SeparatorText(T("skin.mirror"));

    const f32 field = ImGui::GetFontSize() * 5.0f;
    const char* axes[] = {T("skin.mirror.axis.x"), T("skin.mirror.axis.y"),
                          T("skin.mirror.axis.z")};
    i32 axis = static_cast<i32>(tools.mirrorAxis);
    ImGui::SetNextItemWidth(field);
    if (ImGui::Combo(T("skin.mirror.axis"), &axis, axes, IM_ARRAYSIZE(axes)))
        tools.mirrorAxis = static_cast<u8>(axis);
    const char* directions[] = {T("skin.mirror.negative"), T("skin.mirror.positive")};
    i32 direction = tools.mirrorPositive ? 1 : 0;
    ImGui::SetNextItemWidth(field * 1.6f);
    if (ImGui::Combo(T("skin.mirror.direction"), &direction, directions, IM_ARRAYSIZE(directions)))
        tools.mirrorPositive = direction == 1;
    ImGui::Checkbox(T("skin.mirror.topology"), &tools.mirrorTopology);

    if (ImGui::Button(T("skin.mirror.run")))
        overlay_.MirrorWeights();
    if (overlay_.LastUnmapped() != 0)
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), T("skin.mirror.unmapped"),
                           overlay_.LastUnmapped());
    ImGui::SameLine();
    if (ImGui::Button(T("skin.mirror.select")))
        overlay_.SelectMirror();

    // The bone map, with an override per row (§7.5). Rebuilt when the document
    // or the axis moves: it walks every node twice.
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    // Keyed on the session too: every session's generation starts at zero, so
    // another document's map would otherwise be read with this one's nodes.
    if (mirrorsFor_ != session->Generation() || mirrorsAxis_ != tools.mirrorAxis ||
        mirrorsSession_ != session->Serial()) {
        mirrors_ = overlay_.BoneMirrors();
        mirrorsFor_ = session->Generation();
        mirrorsAxis_ = tools.mirrorAxis;
        mirrorsSession_ = session->Serial();
    }
    const f32 rowHeight = ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginChild("##skin.mirror.bones", ImVec2(0.0f, rowHeight * 6.0f),
                          ImGuiChildFlags_Borders)) {
        for (u32 node = 0; node < mirrors_.size() && node < mdl.nodes.nodes.size(); ++node) {
            if (mdl.nodes.nodes[node].kind != wem::NodeKind::Bone)
                continue;
            ImGui::PushID(static_cast<i32>(node));
            const skinning::BoneMirror& found = mirrors_[node];
            const char* source = "skin.mirror.source.none";
            switch (found.source) {
            case skinning::MirrorSource::Override:
                source = "skin.mirror.source.override";
                break;
            case skinning::MirrorSource::Name:
                source = "skin.mirror.source.name";
                break;
            case skinning::MirrorSource::Position:
                source = "skin.mirror.source.position";
                break;
            case skinning::MirrorSource::Self:
                source = "skin.mirror.source.self";
                break;
            default:
                break;
            }
            const std::string& other = found.node < mdl.nodes.nodes.size()
                                           ? mdl.nodes.nodes[found.node].name
                                           : std::string();
            ImGui::SetNextItemWidth(-1.0f);
            char label[192];
            // The arrow comes from the CATALOG rather than from this source: the
            // font atlas is built from the glyphs the catalogs use, so a
            // character spelled here is one the font has no glyph for and
            // draws as a question mark.
            std::snprintf(label, sizeof(label), T("skin.mirror.row"),
                          mdl.nodes.nodes[node].name.c_str(), other.c_str(), T(source));
            if (ImGui::BeginCombo("##mirror", label)) {
                if (ImGui::Selectable(T("skin.mirror.override.clear")))
                    overlay_.SetMirrorOverride(node, wem::kInvalidNode);
                for (u32 to = 0; to < mdl.nodes.nodes.size(); ++to) {
                    if (mdl.nodes.nodes[to].kind != wem::NodeKind::Bone)
                        continue;
                    ImGui::PushID(static_cast<i32>(to));
                    if (ImGui::Selectable(mdl.nodes.nodes[to].name.c_str()))
                        overlay_.SetMirrorOverride(node, to);
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

// ---- Transfer and To LODs (§7.6) ------------------------------------------------

void SkinPanel::BuildTransfer() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    ImGui::SeparatorText(T("skin.transfer"));

    // The default, the first time the section is drawn for this model: every
    // LOD 0 mesh outside the selection (§7.6).
    const auto reset = [&] {
        transferSources_.assign(mdl.meshes.size(), 0);
        for (const u32 mesh : edit::DefaultTransferSources(mdl, session->SkinPicks())) {
            if (mesh < transferSources_.size())
                transferSources_[mesh] = 1;
        }
    };
    if (transferFor_ != session->MeshNumbering() ||
        transferSources_.size() != mdl.meshes.size()) {
        reset();
        transferFor_ = session->MeshNumbering();
    }

    ImGui::TextUnformatted(T("skin.transfer.sources"));
    const f32 rowHeight = ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginChild("##skin.transfer.sources", ImVec2(0.0f, rowHeight * 4.0f),
                          ImGuiChildFlags_Borders)) {
        for (u32 mesh = 0; mesh < mdl.meshes.size(); ++mesh) {
            ImGui::PushID(static_cast<i32>(mesh));
            bool on = transferSources_[mesh] != 0;
            char label[160];
            std::snprintf(label, sizeof(label), "%s  (LOD %u)", mdl.meshes[mesh].name.c_str(),
                          mdl.meshes[mesh].lodLevel);
            if (ImGui::Checkbox(label, &on))
                transferSources_[mesh] = on ? 1 : 0;
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if (ImGui::Button(T("skin.transfer.reset")))
        reset();

    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    ImGui::DragFloat(T("skin.transfer.distance"), &session->SkinTools().transferDistance, 0.01f,
                     0.0f, 0.0f, "%.3f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.transfer.distance.tip"));

    std::vector<u32> sources;
    for (u32 mesh = 0; mesh < transferSources_.size(); ++mesh) {
        if (transferSources_[mesh] != 0)
            sources.push_back(mesh);
    }
    ImGui::BeginDisabled(sources.empty());
    if (ImGui::Button(T("skin.transfer.run")))
        overlay_.TransferWeights(sources);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(T("skin.transfer.tolods")))
        overlay_.TransferToLods();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.transfer.tolods.tip"));
    if (overlay_.LastTransferred() != 0 || overlay_.LastUnreached() != 0)
        ImGui::Text(T("skin.transfer.result"), overlay_.LastTransferred(),
                    overlay_.LastUnreached());
}

// ---- Problems (§5.4) -----------------------------------------------------------

void SkinPanel::BuildProblems() {
    const edit::SkinProblems& problems = overlay_.Frame().problems;
    ImGui::SeparatorText(T("skin.panel.problems"));
    if (!problems.Any()) {
        ImGui::TextDisabled("%s", T("skin.panel.noproblems"));
        return;
    }
    // One button per kind, each selecting its points: the count IS the button
    // (§4.2). The order is the enum's, which is §4.2's.
    static constexpr const char* kKinds[edit::kSkinProblemKinds] = {
        "skin.problem.unskinned",      "skin.problem.unnormalised",
        "skin.problem.overlimit",      "skin.problem.nonbone",
        "skin.problem.writtendiffers", "skin.problem.disagrees",
        "skin.problem.classicmerged",
    };
    for (u32 k = 0; k < edit::kSkinProblemKinds; ++k) {
        if (problems.points[k] == 0)
            continue;
        char label[96];
        std::snprintf(label, sizeof(label), T(kKinds[k]), problems.points[k]);
        if (ImGui::Button(label))
            overlay_.SelectProblem(edit::SkinProblemBit(k));
    }
}

// ---- The stress test's findings (§11.3) -----------------------------------------

void SkinPanel::BuildStress() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::StressState& stress = session->PoseStrip().stress;
    if (!stress.running && stress.rows.empty())
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    ImGui::SeparatorText(T("skin.panel.stress"));
    if (stress.running) {
        ImGui::Text(T("skin.panel.stress.running"), static_cast<int>(stress.at + 1),
                    static_cast<int>(stress.bones.size()));
    }
    if (stress.rows.empty()) {
        if (!stress.running)
            ImGui::TextDisabled("%s", T("skin.panel.stress.clean"));
        return;
    }
    // Worst first, and a click is the point of the row: it puts the bone back
    // where it tore and selects what tore.
    for (usize row = 0; row < stress.rows.size(); ++row) {
        const edit::StressRow& found = stress.rows[row];
        const char* name = found.bone < mdl.nodes.size() ? mdl.nodes.nodes[found.bone].name.c_str()
                                                         : "?";
        char label[160];
        std::snprintf(label, sizeof(label), T("skin.panel.stress.row"), name,
                      static_cast<double>(found.stretch * 100.0f));
        ImGui::PushID(static_cast<i32>(row));
        if (ImGui::Selectable(label))
            overlay_.RecallStressRow(row);
        // The classic column, while that file is shown (§11.3, §12.6).
        if (found.classic > 0.0f) {
            ImGui::SameLine();
            ImGui::TextDisabled(T("skin.panel.stress.classic"),
                                static_cast<double>(found.classic));
        }
        ImGui::PopID();
    }
}

// ---- The classic file (§12.6) ----------------------------------------------------

void SkinPanel::BuildClassic() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !overlay_.ClassicOffered())
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const edit::ClassicSummary summary = edit::SummariseClassic(mdl, overlay_.Frame().Classic());
    ImGui::SeparatorText(T("skin.panel.classic"));
    if (!summary.Any()) {
        ImGui::TextDisabled("%s", T("skin.panel.classic.none"));
        return;
    }

    // Groups: the fullest geosets, against the 256 a `GNDX` byte holds.
    std::string groups;
    for (usize g = 0; g < summary.groups.size() && g < 4; ++g) {
        if (!groups.empty())
            groups += ", ";
        groups += std::to_string(summary.groups[g]);
    }
    ImGui::Text(T("skin.panel.classic.groups"), groups.c_str());
    if (summary.overflowing != 0)
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), T("skin.panel.classic.overflow"),
                           summary.overflowing);
    ImGui::Text(T("skin.panel.classic.snapped"), summary.snapped);

    const auto row = [&](const char* key, u32 count, SkinOverlay::ClassicSet which) {
        char label[96];
        std::snprintf(label, sizeof(label), T(key), count);
        ImGui::BeginDisabled(count == 0);
        if (ImGui::Button(label))
            overlay_.SelectClassic(which, tolerance_);
        ImGui::EndDisabled();
    };
    row("skin.panel.classic.merged", summary.merged, SkinOverlay::ClassicSet::Merged);
    row("skin.panel.classic.pinned", summary.pinned, SkinOverlay::ClassicSet::Pinned);

    // The tolerance measures POSITION, not weights: a 0.8/0.2 point snapped to
    // rigid is invisible where its two bones never move apart (§12.6).
    if (tolerance_ <= 0.0f)
        tolerance_ = edit::DefaultClassicTolerance(mdl);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    ImGui::DragFloat(T("skin.panel.classic.tolerance"), &tolerance_, 0.001f, 0.0f, 0.0f, "%.4f");
    const bool posed = !session->PoseStrip().AtRest();
    ImGui::BeginDisabled(!posed);
    if (ImGui::Button(T("skin.panel.classic.measure")))
        overlay_.SelectClassic(SkinOverlay::ClassicSet::Tolerance, tolerance_);
    ImGui::EndDisabled();
    if (!posed)
        ImGui::TextDisabled("%s", T("skin.panel.classic.atrest"));

    // The pin, and Quantize (§12.6).
    ImGui::Separator();
    const bool any = !session->SkinPicks().Empty();
    ImGui::BeginDisabled(!any);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    if (ImGui::BeginCombo(T("skin.panel.classic.pin"), T("skin.panel.classic.pin.automatic"))) {
        // Automatic, then 1..4: four is the tools' limit (§6.3). Each entry
        // previews the group it would give the primary point.
        if (ImGui::Selectable(T("skin.panel.classic.pin.automatic")))
            overlay_.SetClassicPin(0);
        for (u16 k = 1; k <= 4; ++k) {
            const std::string preview = overlay_.ClassicPinPreview(k);
            char label[160];
            std::snprintf(label, sizeof(label), "%u: %s", static_cast<unsigned>(k),
                          preview.c_str());
            if (ImGui::Selectable(label))
                overlay_.SetClassicPin(k);
        }
        ImGui::EndCombo();
    }
    if (ImGui::Button(T("skin.panel.classic.quantize")))
        overlay_.Quantize();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        // In a document that also carries Reforged, Quantize flattens THOSE
        // weights too: it writes the document, not a second file (§12.6).
        ImGui::SetTooltip("%s", T(session->Document().carries(wem::ProfileId::Wc3Reforged)
                                      ? "skin.panel.classic.quantize.both"
                                      : "skin.panel.classic.quantize.tip"));
    }
}

} // namespace whiteout::flakes
