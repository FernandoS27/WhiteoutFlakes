// The Effects panel's aids for StarCraft II's emitters and trails (X8b).

#include "ui/workspaces/effects/effect_aids.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_gizmo_math.h"
#include "edit/effect_mesh_source.h"
#include "edit/effect_spawn_preview.h"
#include "edit/effect_view.h"
#include "edit/ribbon_forecast_view.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "renderer/particle/base/emitter_desc.h"
#include "renderer/render_service.h"
#include "texture_thumbnail_cache.h"
#include "thumbnail_pool.h"
#include "ui/form_kit.h"
#include "ui/services/material_preview_pool.h"
#include "ui/text_layout.h"
#include "ui/texture_view.h"
#include "ui/widgets.h"
#include "ui/workspaces/effects/effect_aids_shared.h"
#include "ui/workspaces/effects/effect_stage.h"

#include <whiteout/flakes/model_types.h>
#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/models/wem/native/mdx_native.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;
using effect_ui::kWarn;
using effect_ui::Id;

} // namespace

// ---- A StarCraft II trail's Warnings (X8b; SC2 design §12.8, §15.4) ---------------

void EffectAids::BuildSc2Shape(edit::EditSession& session, u32 node) {
    wem::NodeTree& tree = *session.Nodes();
    if (node >= tree.size())
        return;
    const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    const bool mesh = p && p->emitterShape == wem::Sc2EmitterShape::Mesh;
    if (!p || p->isCopy() || !(edit::Sc2ShapeReadsInner(p->emitterShape) || mesh) ||
        !ui::Section("effects.shape.pane", ui::Icon::Primitive))
        return;
    ImGui::PushID("sc2-shape");
    // One edit of the node's properties: what a button or a box does.
    const auto write = [&](auto&& apply) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        if (!apply(std::get<wem::Sc2ParticleEmitterPayload>(props.payload)))
            return;
        if (edit::NodePropsEdit e = edit::SetNodeProps(tree, node, std::move(props)); !e.empty())
            session.Commit(std::move(e));
    };
    const auto tip = [](const char* key) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T(key));
    };
    if (mesh) {
        BuildSc2MeshSources(session, node);
        ImGui::PopID();
        return;
    }
    // The Shell chip: the handles turn it on, never off (D§3.3).
    bool shell = (p->flags & edit::kSc2ShapeCutout) != 0;
    if (ImGui::Checkbox(T("effects.shape.shell"), &shell))
        write([&](wem::Sc2ParticleEmitterPayload& q) {
            q.flags = shell ? q.flags | edit::kSc2ShapeCutout : q.flags & ~edit::kSc2ShapeCutout;
            return true;
        });
    tip("effects.shape.shell.tip");
    if (p->emitterShape == wem::Sc2EmitterShape::Spline) {
        edit::EffectViewOptions& view = session.EffectView();
        ImGui::Checkbox(T("effects.shape.joined"), &view.splineJoined);
        tip("effects.shape.joined.tip");
        ImGui::SameLine();
        ImGui::Checkbox(T("effects.shape.smooth"), &view.splineSmooth);
        tip("effects.shape.smooth.tip");
        // The picked point's segment, else the last; a keyed point's track
        // stays on its point, so only Add, which reorders none, is offered.
        const bool keyed = edit::SplinePointsKeyed(session.Document(), session.ModelIndex(), node);
        const u32 segments = static_cast<u32>(p->splinePoints.size() / 4);
        const bool picked = view.splineNode == node && !view.splinePoints.empty();
        const u32 segment = picked ? view.splinePoints.front() / 4 : (segments > 0 ? segments - 1 : 0);
        const auto op = [&](const char* key, const char* tipKey, bool enabled, auto&& apply) {
            ImGui::BeginDisabled(!enabled);
            const bool pressed = ImGui::SmallButton(T(key));
            ImGui::EndDisabled();
            tip(keyed && !enabled ? "effects.shape.keyed" : tipKey);
            if (pressed) {
                write(apply);
                view.splinePoints.clear();
            }
        };
        op("effects.shape.add_segment", "effects.shape.add_segment.tip", true,
           [](wem::Sc2ParticleEmitterPayload& q) { return edit::AddSplineSegment(q); });
        ImGui::SameLine();
        op("effects.shape.delete_segment", "effects.shape.delete_segment.tip", !keyed && segment < segments,
           [&](wem::Sc2ParticleEmitterPayload& q) { return edit::DeleteSplineSegment(q, segment); });
        ImGui::SameLine();
        op("effects.shape.join", "effects.shape.join.tip", !keyed && segment + 1 < segments,
           [&](wem::Sc2ParticleEmitterPayload& q) { return edit::JoinSplineSegments(q, segment); });
        ImGui::SameLine();
        op("effects.shape.reverse", "effects.shape.reverse.tip", !keyed && segments > 0,
           [](wem::Sc2ParticleEmitterPayload& q) { return edit::ReverseSpline(q); });
    }
    ImGui::PopID();
}

void EffectAids::BuildSc2Direction(edit::EditSession& session, u32 node) {
    wem::NodeTree& tree = *session.Nodes();
    if (node >= tree.size())
        return;
    const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    if (!p || p->isCopy() || !ui::Section("effects.direction.pane", ui::Icon::ForceDirectional))
        return;
    ImGui::PushID("sc2-direction");
    const auto write = [&](auto&& apply) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        apply(std::get<wem::Sc2ParticleEmitterPayload>(props.payload));
        if (edit::NodePropsEdit e = edit::SetNodeProps(tree, node, std::move(props)); !e.empty())
            session.Commit(std::move(e));
    };
    // The launch rule, here too: it changes what Direction draws (D§4.2).
    static constexpr const char* kRules[] = {"edit.velocity.cone", "edit.velocity.radial", "edit.velocity.axis",
                                             "edit.velocity.random", "edit.velocity.mesh_normal"};
    const u32 rule = static_cast<u32>(p->velocityType);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    if (ImGui::BeginCombo(T("effects.direction.rule"), rule < std::size(kRules) ? T(kRules[rule]) : "?")) {
        for (u32 i = 0; i < std::size(kRules); ++i)
            if (ImGui::Selectable(T(kRules[i]), i == rule) && i != rule)
                write([&](wem::Sc2ParticleEmitterPayload& q) { q.velocityType = static_cast<wem::Sc2VelocityType>(i); });
        ImGui::EndCombo();
    }
    bool flat = (p->rotationFlags & edit::kSc2FlattenXY) != 0;
    if (ImGui::Checkbox(T("effects.direction.flat"), &flat))
        write([&](wem::Sc2ParticleEmitterPayload& q) {
            q.rotationFlags = flat ? q.rotationFlags | edit::kSc2FlattenXY : q.rotationFlags & ~edit::kSc2FlattenXY;
        });
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("effects.direction.flat.tip"));
    // What the rule makes of this shape, when it launches with no speed or one way.
    using S = wem::Sc2EmitterShape;
    using V = wem::Sc2VelocityType;
    const char* warning = nullptr;
    if (p->velocityType == V::Radial && p->emitterShape == S::Point)
        warning = "effects.direction.warn.radial";
    else if (p->velocityType == V::Axis &&
             (p->emitterShape == S::Point || p->emitterShape == S::Plane || p->emitterShape == S::Disc))
        warning = "effects.direction.warn.axis";
    else if (p->velocityType == V::MeshNormal && p->emitterShape != S::Mesh)
        warning = "effects.direction.warn.normal";
    if (warning) {
        ui::WrappedTextColored(ui::ChromeInk(kWarn), T(warning));
    }
    ImGui::PopID();
}

void EffectAids::BuildSc2Models(edit::EditSession& session, u32 node) {
    wem::NodeTree& tree = *session.Nodes();
    if (node >= tree.size())
        return;
    const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    if (!p || p->isCopy())
        return;
    const bool on = (p->flags & edit::kSc2ModelParticles) != 0;
    if (!ui::Section("effects.models.pane", ui::Icon::Mesh, on))
        return;
    ImGui::PushID("sc2-models");
    const auto apply = [&](const edit::Sc2ModelsRequest& request) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        modelsNote_ = static_cast<u8>(
            edit::ApplySc2Models(std::get<wem::Sc2ParticleEmitterPayload>(props.payload), request));
        if (edit::NodePropsEdit e = edit::SetNodeProps(tree, node, std::move(props)); !e.empty())
            session.Commit(std::move(e));
    };
    const auto tip = [](const char* key) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T(key));
    };
    std::vector<std::string> paths;
    for (const wem::AssetKey& key : p->models)
        paths.push_back(key.path);
    // A model the Storage Explorer handed back for this node: one more row.
    if (pickedModelNode_ == node && !pickedModel_.empty()) {
        if (std::find(paths.begin(), paths.end(), pickedModel_) == paths.end()) {
            std::vector<std::string> more = paths;
            more.push_back(pickedModel_);
            edit::Sc2ModelsRequest request;
            request.paths = std::move(more);
            apply(request);
        }
        pickedModel_.clear();
        pickedModelNode_ = ~0u;
        ImGui::PopID();
        return;
    }
    bool use = on;
    if (ImGui::Checkbox(T("edit.bit.model_particles"), &use)) {
        edit::Sc2ModelsRequest request;
        request.useModel = use;
        apply(request);
    }
    tip(paths.empty() ? "effects.models.none" : "effects.models.use.tip");
    // Each model a row: its still, its path, its remove.
    const Document* doc = ctx_.app.Documents().Active();
    if (doc && doc->provider && stillsProvider_ != doc->provider.get()) {
        modelStills_ = std::make_unique<tools::ThumbnailPool>(ctx_.app.Service(), doc->provider, 8, 96);
        modelStills_->SetProduct(ProductId::Sc2);
        stillsProvider_ = doc->provider.get();
    }
    if (modelStills_ && !paths.empty()) {
        modelStills_->BeginFrame(++stillsFrame_);
        stillsAsked_ = true;
    }
    const f32 still = ImGui::GetFrameHeight() * 2.0f;
    for (usize i = 0; i < paths.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const gfx::TextureHandle image =
            modelStills_ ? modelStills_->Acquire(paths[i], false, stillsFrame_, static_cast<int>(still)) : gfx::TextureHandle{};
        if (image != gfx::TextureHandle{})
            ImGui::Image(Id(image), ImVec2(still, still));
        else
            ImGui::Dummy(ImVec2(still, still));
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextUnformatted(paths[i].c_str());
        if (ImGui::SmallButton(T("effects.models.remove"))) {
            std::vector<std::string> fewer = paths;
            fewer.erase(fewer.begin() + static_cast<std::ptrdiff_t>(i));
            edit::Sc2ModelsRequest request;
            request.paths = std::move(fewer);
            apply(request);
        }
        ImGui::EndGroup();
        ImGui::PopID();
    }
    if (ImGui::Button(T("effects.models.add"))) {
        pickedModelNode_ = node;
        ctx_.app.Explorer().BeginPick(
            [this](const std::string& path) { pickedModel_ = path; }, StorageExplorerHost::PickKind::Model,
            session.Profile());
    }
    tip("effects.models.add.tip");
    ImGui::SameLine();
    ImGui::TextDisabled("%s", T("effects.models.random"));
    bool swap = (p->flags & edit::kSc2SwapYZ) != 0;
    if (ImGui::Checkbox(T("edit.bit.swap_yz"), &swap)) {
        edit::Sc2ModelsRequest request;
        request.swapYZ = swap;
        apply(request);
    }
    tip("effects.models.swap.tip");
    ImGui::SameLine();
    bool spin = (p->rotationFlags & edit::kSc2RandomSpinAxis) != 0;
    if (ImGui::Checkbox(T("edit.bit.random_spin_axis"), &spin)) {
        edit::Sc2ModelsRequest request;
        request.randomAxis = spin;
        apply(request);
    }
    tip("effects.models.spin.tip");
    // What the game's rule did: Use Model needs a model.
    if (modelsNote_ != 0) {
        ui::WrappedTextColored(ui::ChromeInk(kWarn),
                               T(modelsNote_ == static_cast<u8>(edit::Sc2ModelsNote::TurnedOff)
                                     ? "effects.models.turned_off"
                                     : "effects.models.none"));
        if (on)
            modelsNote_ = 0;
    }
    ImGui::PopID();
}

void EffectAids::BuildSc2MeshSources(edit::EditSession& session, u32 node) {
    wem::NodeTree& tree = *session.Nodes();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const auto& p = std::get<wem::Sc2ParticleEmitterPayload>(tree.nodes[node].payload);
    edit::EffectViewOptions& view = session.EffectView();
    const auto tip = [](const char* key) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T(key));
    };
    const ImVec4 warn = ui::ChromeInk(kWarn);
    // How the sources are seen, and what the pointer does on the stage.
    i32 seen = view.meshView;
    ImGui::RadioButton(T("effects.mesh.weight"), &seen, 0);
    ImGui::SameLine();
    ImGui::RadioButton(T("effects.mesh.density"), &seen, 1);
    view.meshView = static_cast<u8>(seen);
    if (ImGui::Checkbox(T("effects.mesh.pick"), &view.meshPick) && view.meshPick)
        view.meshPaint = false;
    tip("effects.mesh.pick.tip");
    ImGui::SameLine();
    if (ImGui::Checkbox(T("effects.mesh.paint"), &view.meshPaint) && view.meshPaint)
        view.meshPick = false;
    tip("effects.mesh.paint.tip");
    if (view.meshPaint) {
        static constexpr const char* kModes[] = {"effects.mesh.mode.add", "effects.mesh.mode.subtract",
                                                 "effects.mesh.mode.set", "effects.mesh.mode.smooth"};
        i32 mode = view.brushMode;
        if (ImGui::BeginCombo(T("effects.mesh.mode"), T(kModes[std::min<i32>(mode, 3)]))) {
            for (i32 i = 0; i < 4; ++i)
                if (ImGui::Selectable(T(kModes[i]), mode == i))
                    view.brushMode = static_cast<u8>(i);
            ImGui::EndCombo();
        }
        ui::SliderFloat(T("effects.mesh.strength"), &view.brushStrength, 0.0f, 1.0f, "%.2f");
        ui::SliderFloat(T("effects.mesh.radius"), &view.brushRadius, 4.0f, 200.0f, "%.0f px");
        if (view.brushMode == static_cast<u8>(edit::WeightPaint::Set))
            ui::SliderFloat(T("effects.mesh.value"), &view.brushValue, 0.0f, 255.0f, "%.0f");
    }

    // The sources, each with its own remove and Paint on a copy.
    ImGui::SeparatorText(T("effects.mesh.sources"));
    if (p.shapeSections.empty())
        ImGui::TextDisabled("%s", T("effects.mesh.none"));
    std::optional<u32> removed, copied;
    for (usize i = 0; i < p.shapeSections.size(); ++i) {
        const u32 entry = p.shapeSections[i];
        const u32 m = wem::Sc2ShapeSectionMesh(entry), s = wem::Sc2ShapeSectionIndex(entry);
        ImGui::PushID(static_cast<i32>(i));
        if (ImGui::SmallButton("x"))
            removed = entry;
        tip("effects.mesh.remove.tip");
        ImGui::SameLine();
        if (ImGui::SmallButton(T("effects.mesh.copy")))
            copied = entry;
        tip("effects.mesh.copy.tip");
        ImGui::SameLine();
        if (m < model.meshes.size())
            ImGui::Text("%s #%u", model.meshes[m].name.c_str(), s);
        else
            ImGui::TextDisabled("#%u #%u", m, s);
        // The colour is the mesh's: a material that reads it shows the paint.
        if (m < model.meshes.size() && s < model.meshes[m].sections.size())
            if (const wem::Material* material =
                    wem::Resolve(model, model.meshes[m].sections[s].materialSlot, session.DrawnProfile()))
                if (const auto* block = std::get_if<wem::native::M3Material>(&material->Native()))
                    if (const auto* standard = std::get_if<wem::native::M3Standard>(&block->body);
                        standard && (standard->flags & wem::native::M3MaterialFlag::VertexColor) ==
                                        wem::native::M3MaterialFlag::VertexColor &&
                        (model.meshes[m].sections[s].flags & wem::SectionFlags::Hidden) != wem::SectionFlags::Hidden)
                        ImGui::TextColored(warn, "%s", T("effects.mesh.material_reads"));
        ImGui::PopID();
    }
    if (removed) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        std::vector<u32>& entries = std::get<wem::Sc2ParticleEmitterPayload>(props.payload).shapeSections;
        entries.erase(std::remove(entries.begin(), entries.end(), *removed), entries.end());
        if (edit::NodePropsEdit e = edit::SetNodeProps(tree, node, std::move(props)); !e.empty())
            session.Commit(std::move(e));
    }
    if (copied)
        edit::PaintOnCopy(session, node, *copied);

    // What the game reads of them: the red only where every source has colour,
    // and a triangle by its index, not its size.
    const auto& now = std::get<wem::Sc2ParticleEmitterPayload>(tree.nodes[node].payload).shapeSections;
    if (!now.empty() && !edit::SourcesColoured(model, now))
        ui::WrappedTextColored(warn, T("effects.mesh.no_colour"));
    const edit::SpawnDensity density =
        edit::SpawnDensityOf(edit::SpawnTrianglesOf(model, edit::SourceFaces(model, now)));
    if (density.densest > edit::kDenseWarning) {
        char text[256];
        std::snprintf(text, sizeof(text), T("effects.mesh.dense"), static_cast<double>(density.densest));
        ui::WrappedTextColored(warn, text);
    }
}

void EffectAids::BuildSc2Trail(edit::EditSession& session, u32 node, std::span<const edit::TrailFinding> findings) {
    if (findings.empty() || !ui::Section("effects.warnings", ui::Icon::ViewProblems))
        return;
    ImGui::PushID("sc2-trail-warnings");
    static constexpr const char* kChannels[] = {"edit.field.yaw", "edit.field.pitch", "edit.field.speed",
                                                "edit.field.size", "edit.field.alpha"};
    wem::NodeTree& tree = *session.Nodes();
    for (usize i = 0; i < findings.size(); ++i) {
        const edit::TrailFinding& x = findings[i];
        char text[256] = "";
        char fix[128] = "";
        switch (x.kind) {
        case edit::TrailFindingKind::Coarse:
            i18n::Format(text, sizeof(text),
                         x.aliased ? "effects.find.aliased" : "effects.find.coarse",
                         T(kChannels[std::min<usize>(x.channel, std::size(kChannels) - 1)]),
                         static_cast<double>(x.measure));
            std::snprintf(fix, sizeof(fix), T("effects.find.fix.divisions"), static_cast<double>(x.fix));
            break;
        case edit::TrailFindingKind::EdgeOn:
            std::snprintf(text, sizeof(text), T("effects.find.edge_on"), static_cast<double>(100.0f * x.measure));
            std::snprintf(fix, sizeof(fix), "%s", T("effects.find.fix.tangents"));
            break;
        case edit::TrailFindingKind::Faceted:
            std::snprintf(text, sizeof(text), T("effects.find.faceted"), static_cast<double>(x.measure));
            std::snprintf(fix, sizeof(fix), T("effects.find.fix.divisions"), static_cast<double>(x.fix));
            break;
        case edit::TrailFindingKind::ShortOfLength:
            std::snprintf(text, sizeof(text), T("effects.find.short"), static_cast<double>(x.measure));
            std::snprintf(fix, sizeof(fix), T("effects.find.fix.max_length"), static_cast<double>(x.fix));
            break;
        case edit::TrailFindingKind::NothingToDraw:
            std::snprintf(text, sizeof(text), "%s",
                          T(x.channel == edit::kNothingDivisions  ? "effects.find.nothing.divisions"
                            : x.channel == edit::kNothingInactive ? "effects.find.nothing.inactive"
                                                                  : "effects.forecast.nothing"));
            break;
        case edit::TrailFindingKind::BillboardTwist:
            std::snprintf(text, sizeof(text), "%s", T("effects.find.billboard_twist"));
            break;
        }
        ui::WrappedTextColored(ui::ChromeInk(kWarn), text);
        if (fix[0] == '\0' || node >= tree.size())
            continue;
        ImGui::PushID(static_cast<int>(i));
        // One edit of the node's properties: the fix, in one journal entry.
        if (ImGui::SmallButton(fix)) {
            edit::NodeProps before = edit::CaptureNodeProps(tree, node);
            auto& ribbon = std::get<wem::Sc2RibbonEmitterPayload>(tree.nodes[node].payload);
            if (x.kind == edit::TrailFindingKind::EdgeOn)
                ribbon.flags |= edit::kAccurateTangents;
            else if (x.kind == edit::TrailFindingKind::ShortOfLength)
                ribbon.maxLength.initValue = x.fix;
            else
                ribbon.divisions = x.fix;
            session.Commit(edit::MakePropsEdit(tree, node, std::move(before)));
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}

} // namespace whiteout::flakes
