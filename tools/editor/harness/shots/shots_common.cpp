#include "harness/shots/shots_common.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_gizmo_math.h"
#include "edit/pose_stage_edits.h"
#include "edit/profile_edits.h"

#include <utility>

namespace whiteout::flakes::shots {

namespace wem = ::whiteout::models::wem;

/// The profile-mask shots' second profile: the other Warcraft III one, derived
/// from the edited one, so a mask has two profiles to say yes or no to.
bool AddSiblingProfileForShot(edit::EditSession& session) {
    const wem::ProfileId active = session.Profile();
    if (active == wem::ProfileId::Generic)
        return true;
    const wem::ProfileId other =
        active == wem::ProfileId::Wc3Classic ? wem::ProfileId::Wc3Reforged : wem::ProfileId::Wc3Classic;
    if (session.Document().carries(other))
        return true;
    return session.Commit(edit::AddProfile(session.Document(), other, active, active));
}

/// The constraint shots' constraint: a Position on the weapon's node, or the
/// first bone with a child, pulling it onto the node farthest from it, so the
/// mesh it carries has to go with it. The node is selected.
bool ConstrainForShot(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree* nodes = session.Nodes();
    if (!nodes)
        return false;
    const wem::NodeTree& tree = *nodes;
    u32 driven = wem::kInvalidNode;
    for (u32 i = 0; i < tree.size() && driven == wem::kInvalidNode; ++i)
        if (tree.nodes[i].name.find("weapon") != std::string::npos)
            driven = i;
    for (u32 i = 0; i < tree.size() && driven == wem::kInvalidNode; ++i)
        if (tree.nodes[i].kind == wem::NodeKind::Bone && !tree.children(i).empty())
            driven = i;
    if (driven == wem::kInvalidNode)
        return false;
    const Vector3f at = tree.worldBind(driven).translation;
    u32 source = wem::kInvalidNode;
    f32 farthest = 0.0f;
    for (u32 i = 0; i < tree.size(); ++i) {
        bool under = false;
        for (u32 up = i; up < tree.size() && !under; up = tree.nodes[up].parent)
            under = up == driven;
        const f32 d = (tree.worldBind(i).translation - at).length();
        if (!under && d > farthest) {
            farthest = d;
            source = i;
        }
    }
    if (source == wem::kInvalidNode)
        return false;
    session.Commit(edit::AddStage(document, model, wem::StageKind::Position, {driven}, {source}, "Position"));
    session.Selection().Set(driven);
    return true;
}

/// The viewport bar's plate a shot's name ends in, or none.
ViewportMenu::Plate ShotPlate(std::string_view panel) {
    const auto ends = [&](std::string_view suffix) {
        return panel.size() > suffix.size() && panel.substr(panel.size() - suffix.size()) == suffix;
    };
    if (ends("-view"))
        return ViewportMenu::Plate::View;
    if (ends("-shading"))
        return ViewportMenu::Plate::Shading;
    if (ends("-show"))
        return ViewportMenu::Plate::Show;
    return ViewportMenu::Plate::None;
}

/// -shape-<kind>[-shell] (EDIT_MODE_SC2_EFFECTS_PLAN.md X2's shots): @p node
/// drawn as that shape, its shell on, @p k record units to a step of its size,
/// whatever the file holds.
void ShotShape(edit::EditSession& session, u32 node, std::string_view rest, f32 k) {
    auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&session.Nodes()->nodes[node].payload);
    if (!par)
        return;
    static constexpr std::pair<std::string_view, wem::Sc2EmitterShape> kShapes[] = {
        {"point", wem::Sc2EmitterShape::Point},       {"plane", wem::Sc2EmitterShape::Plane},
        {"sphere", wem::Sc2EmitterShape::Sphere},     {"box", wem::Sc2EmitterShape::Box},
        {"cylinder", wem::Sc2EmitterShape::Cylinder}, {"disc", wem::Sc2EmitterShape::Disc},
        {"spline", wem::Sc2EmitterShape::Spline}};
    for (const auto& [name, shape] : kShapes)
        if (rest.rfind(name, 0) == 0)
            par->emitterShape = shape;
    par->shapeOuter.initValue = Vector3f{1.2f, 0.8f, 0.6f} * k;
    par->shapeInner.initValue = par->shapeOuter.initValue * 0.5f;
    par->outerRadius.initValue = 0.6f * k;
    par->innerRadius.initValue = 0.3f * k;
    if (par->emitterShape == wem::Sc2EmitterShape::Spline) {
        par->splinePoints.clear();
        edit::AddSplineSegment(*par);
        edit::AddSplineSegment(*par);
        for (wem::Sc2Property<Vector3f>& point : par->splinePoints)
            point.initValue = (point.initValue - Vector3f{1.5f, 0.0f, 0.0f}) * (0.6f * k);
        par->splinePoints[1].initValue.z += 0.4f * k;
        par->splinePoints[2].initValue.z += 0.4f * k;
        par->splinePoints[6].initValue.y += 0.4f * k;
        par->outerRadius.initValue = 0.12f * k;
        par->innerRadius.initValue = 0.06f * k;
        par->lowerBound.initValue = 0.1f;
        par->upperBound.initValue = 0.9f;
    }
    if (rest.find("-shell") != std::string_view::npos)
        par->flags |= edit::kSc2ShapeCutout;
    else
        par->flags &= ~edit::kSc2ShapeCutout;
    session.MarkWritten();
}

void SelectMeshesForShot(ViewerApp& app, const std::vector<u32>& meshes) {
    edit::EditSession* session = app.Edit().Session();
    if (!session || meshes.empty())
        return;
    session->MeshPicks().SetAll(meshes);
    session->MeshPicks().Add(meshes.front());
}

} // namespace whiteout::flakes::shots
