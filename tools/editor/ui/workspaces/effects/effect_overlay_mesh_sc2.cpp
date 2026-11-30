// The Effects overlay's StarCraft II mesh emitter (EDIT_MODE_SC2_EFFECTS_PLAN.md
// X3, D§3.5): the sources as the stage poses them, coloured by their weight
// (red) or by the share of particles each triangle gets per unit of area; Pick
// sections over the model's ghost; and Paint's brush on the red.

#include "ui/workspaces/effects/effect_overlay.h"

#include "camera_project.h"
#include "edit/edit_session.h"
#include "edit/effect_mesh_source.h"
#include "edit/effect_spawn_preview.h"
#include "edit/effect_stage_doc.h"
#include "edit/effect_view.h"
#include "edit/node_edits.h"
#include "ui/theme_ink.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;

/// What the pointer is on, as a handle in hand is drawn.
ImU32 Hot() {
    return ui::Ink(ui::Colors().active);
}

/// The nearest triangle the ray meets, by its distance; none for a miss.
std::optional<f32> RayTriangle(const Vector3f& origin, const Vector3f& dir, const Vector3f& a, const Vector3f& b,
                               const Vector3f& c) {
    const Vector3f e1 = b - a, e2 = c - a;
    const Vector3f p = cross(dir, e2);
    const f32 det = e1.dot(p);
    if (std::abs(det) < 1e-12f)
        return std::nullopt;
    const f32 inv = 1.0f / det;
    const Vector3f s = origin - a;
    const f32 u = s.dot(p) * inv;
    if (u < 0.0f || u > 1.0f)
        return std::nullopt;
    const Vector3f q = cross(s, e1);
    const f32 w = dir.dot(q) * inv;
    if (w < 0.0f || u + w > 1.0f)
        return std::nullopt;
    const f32 t = e2.dot(q) * inv;
    return t > 0.0f ? std::optional<f32>(t) : std::nullopt;
}

/// Density's ink: white at the mean, blue below it, orange above, alpha @p a.
ImU32 DensityInk(f32 d, f32 a) {
    const f32 alpha = 255.0f * a;
    if (d < 1.0f) {
        const f32 t = std::clamp(1.0f - d, 0.0f, 1.0f);
        return IM_COL32(static_cast<int>(255 - 175 * t), static_cast<int>(255 - 135 * t), 255, static_cast<int>(alpha));
    }
    const f32 t = std::clamp((d - 1.0f) / 3.0f, 0.0f, 1.0f);
    return IM_COL32(255, static_cast<int>(255 - 115 * t), static_cast<int>(255 - 235 * t), static_cast<int>(alpha));
}

} // namespace

std::vector<edit::SpawnTriangle> EffectOverlay::Sc2SourceTriangles(const edit::EditSession& session, u32 stageNode,
                                                                 const edit::StageDocument& stage,
                                                                 const edit::NodePose& pose) const {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::Model& staged = stage.document.models[0];
    const auto* par = stageNode < staged.nodes.size()
                          ? std::get_if<wem::Sc2ParticleEmitterPayload>(&staged.nodes.nodes[stageNode].payload)
                          : nullptr;
    std::vector<edit::SpawnTriangle> triangles;
    if (!par)
        return triangles;
    std::vector<std::vector<Vector3f>> posed(staged.meshes.size());
    for (u32 m = 0; m < stage.sourceMeshes.size() && m < staged.meshes.size(); ++m)
        posed[m] = edit::PosedPositions(staged.meshes[m], pose.skin);
    std::vector<u32> modelEntries;
    for (const u32 entry : par->shapeSections)
        if (const u32 m = wem::Sc2ShapeSectionMesh(entry); m < stage.sourceMeshes.size())
            modelEntries.push_back(wem::Sc2ShapeSection(stage.sourceMeshes[m], wem::Sc2ShapeSectionIndex(entry)));
    const bool coloured = edit::SourcesColoured(model, modelEntries);
    for (const edit::SourceFace& f : edit::SourceFaces(staged, par->shapeSections)) {
        const u32 source = f.mesh < stage.sourceMeshes.size() ? stage.sourceMeshes[f.mesh] : wem::kInvalidIndex;
        edit::SpawnTriangle t;
        for (int c = 0; c < 3; ++c) {
            t.p[c] = f.vertex[c] < posed[f.mesh].size() ? posed[f.mesh][f.vertex[c]] : Vector3f{};
            t.red[c] = coloured && source < model.meshes.size() ? edit::CornerRed(model.meshes[source], f.corner[c])
                                                                 : u8{255};
        }
        triangles.push_back(t);
    }
    return triangles;
}

void EffectOverlay::BuildSc2Mesh(edit::EditSession& session, u32 node, u32 stageNode,
                                 const edit::StageDocument& stage, const edit::NodePose& pose,
                                 const Matrix44f& toRender, const tools::CameraProjection& projection,
                                 const ImVec2& pointer, bool offered) {
    edit::EffectViewOptions& view = session.EffectView();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::Model& staged = stage.document.models[0];
    const auto* stagedPar = stageNode < staged.nodes.size()
                                ? std::get_if<wem::Sc2ParticleEmitterPayload>(&staged.nodes.nodes[stageNode].payload)
                                : nullptr;
    if (!stagedPar)
        return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const auto toScreen = [&](const Vector3f& document, ImVec2& at) {
        return tools::WorldToScreen(projection, transform_point(document, toRender), &at);
    };
    Vector3f rayOrigin, rayDir;
    tools::ScreenToRay(projection, pointer, &rayOrigin, &rayDir);
    // The ray in the document's space, where the meshes are.
    const Matrix44f toDocument = Matrix44f::inverse(toRender);
    const Vector3f docOrigin = transform_point(rayOrigin, toDocument);
    Vector3f docDir = transform_point(rayOrigin + rayDir, toDocument) - docOrigin;
    docDir = docDir * (1.0f / std::max(docDir.length(), 1e-12f));
    const bool inView = offered && !ImGui::GetIO().WantCaptureMouse;

    // ---- The sources: the stage's copies, posed; their red the model's ----
    std::vector<std::vector<Vector3f>> posed(staged.meshes.size());
    for (u32 m = 0; m < stage.sourceMeshes.size() && m < staged.meshes.size(); ++m)
        posed[m] = edit::PosedPositions(staged.meshes[m], pose.skin);
    std::vector<u32> modelEntries;
    for (const u32 entry : stagedPar->shapeSections)
        if (const u32 m = wem::Sc2ShapeSectionMesh(entry); m < stage.sourceMeshes.size())
            modelEntries.push_back(wem::Sc2ShapeSection(stage.sourceMeshes[m], wem::Sc2ShapeSectionIndex(entry)));
    const std::vector<edit::SpawnTriangle> triangles = Sc2SourceTriangles(session, stageNode, stage, pose);
    const edit::SpawnDensity density = edit::SpawnDensityOf(triangles);
    // Back to front, each triangle in its view: Weight black to red at each
    // corner, Density by its share per unit of area.
    std::vector<std::pair<f32, usize>> order;
    for (usize i = 0; i < triangles.size(); ++i) {
        const Vector3f mid = transform_point((triangles[i].p[0] + triangles[i].p[1] + triangles[i].p[2]) * (1.0f / 3.0f),
                                             toRender);
        order.push_back({(mid - projection.eye).dot(projection.forward), i});
    }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    for (const auto& [depth, i] : order) {
        ImVec2 at[3];
        bool seen = true;
        for (int c = 0; c < 3; ++c)
            seen = seen && toScreen(triangles[i].p[c], at[c]);
        if (!seen)
            continue;
        dl->PrimReserve(3, 3);
        const ImDrawIdx base = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
        for (int c = 0; c < 3; ++c) {
            const ImU32 ink = view.meshView == 1 ? DensityInk(density.density[i], 0.6f)
                                                 : IM_COL32(triangles[i].red[c], 0, 0, 170);
            dl->PrimWriteVtx(at[c], uv, ink);
        }
        dl->PrimWriteIdx(base);
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1));
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + 2));
    }

    // ---- Pick sections: the model's ghost, a click or a marquee ----
    if (view.meshPick && !view.meshPaint) {
        struct Hit {
            u32 mesh = wem::kInvalidIndex, section = 0;
            f32 t = 1e30f;
        } hit;
        for (u32 m = 0; m < model.meshes.size(); ++m) {
            const wem::Mesh& mesh = model.meshes[m];
            for (u32 s = 0; s < mesh.sections.size(); ++s) {
                const u32 entry = wem::Sc2ShapeSection(m, s);
                const std::vector<edit::SourceFace> ghost = edit::SourceFaces(model, std::span<const u32>(&entry, 1));
                const bool picked = std::find(modelEntries.begin(), modelEntries.end(), entry) != modelEntries.end();
                const std::span<const Vector3f> rest =
                    mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
                for (const edit::SourceFace& f : ghost) {
                    const Vector3f p[3] = {rest[f.vertex[0]], rest[f.vertex[1]], rest[f.vertex[2]]};
                    if (const std::optional<f32> t = RayTriangle(docOrigin, docDir, p[0], p[1], p[2]); t && *t < hit.t)
                        hit = {m, s, *t};
                    ImVec2 at[3];
                    if (toScreen(p[0], at[0]) && toScreen(p[1], at[1]) && toScreen(p[2], at[2]))
                        dl->AddTriangle(at[0], at[1], at[2],
                                        picked ? IM_COL32(240, 150, 70, 120) : IM_COL32(200, 205, 215, 40), 1.0f);
                }
            }
        }
        // The section under the pointer, outlined whole.
        if (hit.mesh != wem::kInvalidIndex && inView && !meshMarquee_) {
            const u32 entry = wem::Sc2ShapeSection(hit.mesh, hit.section);
            const std::span<const Vector3f> rest =
                model.meshes[hit.mesh].attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
            for (const edit::SourceFace& f : edit::SourceFaces(model, std::span<const u32>(&entry, 1))) {
                ImVec2 at[3];
                if (toScreen(rest[f.vertex[0]], at[0]) && toScreen(rest[f.vertex[1]], at[1]) &&
                    toScreen(rest[f.vertex[2]], at[2]))
                    dl->AddTriangle(at[0], at[1], at[2], Hot(), 1.5f);
            }
        }
        if (inView)
            wantsMouse_ = true;
        // A click toggles the section under it; a drag on nothing is a marquee
        // that adds every section it crosses. One entry a gesture.
        const auto commit = [&](const std::vector<u32>& entries) {
            wem::NodeTree& tree = *session.Nodes();
            edit::NodeProps props = edit::CaptureNodeProps(tree, node);
            std::get<wem::Sc2ParticleEmitterPayload>(props.payload).shapeSections = entries;
            if (edit::NodePropsEdit e = edit::SetNodeProps(tree, node, std::move(props)); !e.empty())
                session.Commit(std::move(e));
        };
        const auto& current = std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[node].payload).shapeSections;
        if (inView && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (hit.mesh != wem::kInvalidIndex) {
                std::vector<u32> entries = current;
                const u32 entry = wem::Sc2ShapeSection(hit.mesh, hit.section);
                if (const auto at = std::find(entries.begin(), entries.end(), entry); at != entries.end())
                    entries.erase(at);
                else
                    entries.push_back(entry);
                commit(entries);
            } else {
                meshMarquee_ = true;
                meshMarqueeFrom_ = pointer;
            }
        }
        if (meshMarquee_) {
            const ImVec2 lo(std::min(meshMarqueeFrom_.x, pointer.x), std::min(meshMarqueeFrom_.y, pointer.y));
            const ImVec2 hi(std::max(meshMarqueeFrom_.x, pointer.x), std::max(meshMarqueeFrom_.y, pointer.y));
            dl->AddRect(lo, hi, Hot(), 0.0f, 0, 1.0f);
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                meshMarquee_ = false;
                std::vector<u32> entries = current;
                for (u32 m = 0; m < model.meshes.size(); ++m) {
                    const std::span<const Vector3f> rest =
                        model.meshes[m].attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
                    for (u32 s = 0; s < model.meshes[m].sections.size(); ++s) {
                        const u32 entry = wem::Sc2ShapeSection(m, s);
                        if (std::find(entries.begin(), entries.end(), entry) != entries.end())
                            continue;
                        for (const edit::SourceFace& f : edit::SourceFaces(model, std::span<const u32>(&entry, 1))) {
                            ImVec2 at;
                            if (toScreen((rest[f.vertex[0]] + rest[f.vertex[1]] + rest[f.vertex[2]]) * (1.0f / 3.0f), at) &&
                                at.x >= lo.x && at.x <= hi.x && at.y >= lo.y && at.y <= hi.y) {
                                entries.push_back(entry);
                                break;
                            }
                        }
                    }
                }
                if (entries != current)
                    commit(entries);
            }
        }
        return;
    }

    // ---- Paint: the brush on the posed sources, one stroke a drag ----
    if (!view.meshPaint)
        return;
    f32 nearest = 1e30f;
    Vector3f at{0, 0, 0};
    for (const edit::SpawnTriangle& t : triangles)
        if (const std::optional<f32> d = RayTriangle(docOrigin, docDir, t.p[0], t.p[1], t.p[2]); d && *d < nearest) {
            nearest = *d;
            at = docOrigin + docDir * *d;
        }
    const bool onSource = nearest < 1e29f;
    if (inView)
        wantsMouse_ = true;
    if (onSource) {
        ImVec2 centre;
        if (toScreen(at, centre))
            dl->AddCircle(centre, view.brushRadius, Hot(), 48, 1.5f);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) && weightStroke_) {
        weightStroke_->Cancel();
        weightStroke_.reset();
        return;
    }
    if (inView && onSource && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        weightStroke_ = std::make_unique<edit::WeightStroke>(session, node);
    if (weightStroke_ && ImGui::IsMouseDown(ImGuiMouseButton_Left) && onSource) {
        // The brush's world radius where it touches, the dab's vertices those
        // within it with a linear falloff.
        const f32 radius = std::max(tools::WorldSizeForPixels(projection, transform_point(at, toRender), view.brushRadius) /
                                        std::max(Vector3f{toRender.data[0][0], toRender.data[0][1], toRender.data[0][2]}.length(), 1e-6f),
                                    1e-6f);
        for (u32 sm = 0; sm < stage.sourceMeshes.size(); ++sm) {
            std::vector<u32> vertices;
            std::vector<f32> strength;
            for (u32 v = 0; v < posed[sm].size(); ++v)
                if (const f32 d = (posed[sm][v] - at).length(); d <= radius) {
                    vertices.push_back(v);
                    strength.push_back(view.brushStrength * (1.0f - d / radius));
                }
            if (!vertices.empty())
                weightStroke_->Dab(stage.sourceMeshes[sm], vertices, strength,
                                   static_cast<edit::WeightPaint>(view.brushMode), view.brushValue);
        }
    }
    if (weightStroke_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (&weightStroke_->Session() == &session)
            weightStroke_->Commit();
        weightStroke_.reset();
    }
}

} // namespace whiteout::flakes
