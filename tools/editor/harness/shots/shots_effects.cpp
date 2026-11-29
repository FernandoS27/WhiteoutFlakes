// ViewerUI's shot scenarios for the Effects workspace.

#include "ui/viewer_ui.h"
#include "harness/shots/shot_table.h"
#include "harness/shots/shots_common.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_gizmo_math.h"
#include "edit/effect_life.h"
#include "edit/effect_mesh_source.h"
#include "edit/effect_stage_doc.h"
#include "edit/effect_view.h"
#include "settings_ini.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using shots::ShotPlate;
using shots::ShotShape;

namespace {

/// X4's shots (EDIT_MODE_SC2_EFFECTS_PLAN.md X4): @p node set up so the tool
/// has what it draws. -direction-<rule> launches by that rule from a shape that
/// shows it; -flight-band draws every range, drag included; -kill, -noise and
/// -bounce give Field its sphere, its tube and a fall to the grid. @p reach is
/// the system's in the record's units.
void ShotFlight(edit::EditSession& session, u32 node, std::string_view panel, f32 reach) {
    auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&session.Nodes()->nodes[node].payload);
    if (!par)
        return;
    using V = wem::Sc2VelocityType;
    static constexpr std::pair<std::string_view, V> kRules[] = {
        {"-direction-cone", V::Cone},     {"-direction-flat", V::Cone},       {"-direction-radial", V::Radial},
        {"-direction-axis", V::Axis},     {"-direction-random", V::Random},   {"-direction-normal", V::MeshNormal}};
    for (const auto& [name, rule] : kRules)
        if (panel.find(name) != std::string_view::npos) {
            par->velocityType = rule;
            // Born across a shape, so where each is born shows in its launch.
            if (rule == V::Radial || rule == V::Random)
                ShotShape(session, node, "sphere", std::max(reach / 4.5f, 0.2f));
            if (rule == V::Axis)
                ShotShape(session, node, "box", std::max(reach / 4.5f, 0.2f));
            if (name == "-direction-flat") {
                par->rotationFlags |= edit::kSc2FlattenXY;
                par->initialPitch.initValue = 35.0f;
                par->initialVertical.initValue = 0.5f;
                par->initialHorizontal.initValue = 0.6f;
            }
        }
    const f32 life = std::max(par->lifetime.initValue, 0.1f);
    const f32 longest = (par->additionalFlags & edit::kSc2LifespanRandomize)
                            ? std::max(life, par->lifetimeRandom.initValue)
                            : life;
    if (panel.find("-flight-band") != std::string_view::npos) {
        par->additionalFlags |= edit::kSc2SpeedRandomize | edit::kSc2LifespanRandomize | edit::kSc2MassRandomize;
        par->initialSpeedRandom.initValue = par->initialSpeed.initValue * 1.5f;
        par->lifetimeRandom.initValue = life * 1.5f;
        par->massRandom = par->mass * 2.0f;
        // A drag whose bar stands inside the view: x = v·m ÷ drag at 0.7 of the life's reach.
        if (par->drag <= 0.0f)
            par->drag = par->mass / (0.7f * life);
    }
    if (panel.find("-kill") != std::string_view::npos) {
        // A box past the sphere's reach, so its corners show red.
        ShotShape(session, node, "box", std::max(reach / 2.5f, 0.2f));
        par->killRadius = (0.25f * reach) * (0.25f * reach);
    }
    if (panel.find("-noise") != std::string_view::npos && par->noiseAmplitude <= 0.0f) {
        par->noiseAmplitude = 0.08f * reach;
        par->noiseFrequency = 4.0f;
        par->noiseCoherence = 1.0f;
        par->noiseEdge = 0.3f;
    }
    // -look-<type> (X5): Look on the system drawn as that instance type.
    if (const usize at = panel.find("-look-"); at != std::string_view::npos) {
        static constexpr std::pair<std::string_view, wem::Sc2ParticleInstance> kTypes[] = {
            {"billboard", wem::Sc2ParticleInstance::Billboard},
            {"tail", wem::Sc2ParticleInstance::Tail},
            {"travel", wem::Sc2ParticleInstance::FaceTravelDir},
            {"world", wem::Sc2ParticleInstance::FaceWorldDir},
            {"axis", wem::Sc2ParticleInstance::SingleAxis},
            {"terraindir", wem::Sc2ParticleInstance::TerrainDirOriented},
            {"terrain", wem::Sc2ParticleInstance::TerrainOriented},
            {"emitter", wem::Sc2ParticleInstance::EmitterOriented},
            {"physics", wem::Sc2ParticleInstance::PhysicsOriented},
            {"pinned", wem::Sc2ParticleInstance::Pinned},
            {"trail", wem::Sc2ParticleInstance::Trail}};
        const std::string_view type = panel.substr(at + 6);
        for (const auto& [name, kind] : kTypes)
            if (type.rfind(name, 0) == 0) {
                par->instanceType = kind;
                break;
            }
        // Sizes and turns that read at each moment, and a facing to point.
        par->sizeAnimation.initValue = Vector3f{0.08f, 0.16f, 0.05f} * reach;
        par->rotationAnimation.initValue = {0.0f, 0.6f, 1.2f};
        par->instanceAngle = {0.3f, -0.4f, 0.85f};
        par->tailLength = 1.5f;
        par->instanceDistance = 0.5f;
        par->flags &= ~edit::kSc2ModelParticles;
    }
    if (panel.find("-bounce") != std::string_view::npos) {
        // A throw at 45° that lands mid-life: gravity pulls toward −Z when negative.
        par->velocityType = wem::Sc2VelocityType::Cone;
        par->initialYaw.initValue = 0.0f;
        par->initialPitch.initValue = 45.0f;
        par->initialSpeed.initValue = 1.5f * reach / longest;
        par->gravity = -4.0f * reach / (longest * longest);
        par->flags |= edit::kSc2CollideTerrain;
        par->bounce = 0.6f;
        par->friction = 0.8f;
        par->collisionDieBounce = 0;
    }
    session.MarkWritten();
}

} // namespace

// The Effects workspace (EDIT_MODE_EFFECTS_PLAN.md P1 step 19): on the
// effect WDX_EFFECT_NAME names, else the first; -empty wants a model with none.
std::optional<bool> ViewerUI::OpenEffectsForShot(std::string_view panel) {
    ViewerApp& app = ctx_.app;
    if (panel.rfind("edit-effects", 0) == 0) {
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Effects);
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        const std::vector<u32> effects =
            edit::EffectNodes(session->Document(), session->ModelIndex(), session->DrawnProfile());
        if (panel == "edit-effects-empty")
            return effects.empty();
        if (effects.empty())
            return false;
        // StarCraft II's (EDIT_MODE_SC2_EFFECTS_PLAN.md §1.1 item 18): the name
        // picks the kind -- -ribbon- a trail, -spline- a spline ribbon, -field- a
        // force field, -copy- a PARC, else a particle system -- and the tool,
        // from one table.
        if (panel.rfind("edit-effects-sc2", 0) == 0) {
            // A trailing @rollout opens that rollout of the form alone.
            if (const usize at = panel.find('@'); at != std::string_view::npos) {
                nodeInspector_.OpenRolloutForShot(std::string(panel.substr(at + 1)));
                panel = panel.substr(0, at);
            }
            const wem::NodeTree& tree = session->Document().models[session->ModelIndex()].nodes;
            const bool spline =
                panel.find("-spline") != std::string::npos && panel.find("-shape-spline") == std::string::npos;
            const bool trail = !spline && panel.find("-ribbon") != std::string::npos;
            const bool field = panel.find("-field") != std::string::npos;
            const bool copy = panel.find("-copy") != std::string::npos;
            // A ribbon that shows what the shot is of (X8b, X8c): a yaw or
            // pitch wave, noise, a wave under four segments a cycle.
            const auto shows = [&](const wem::Sc2RibbonEmitterPayload& r) {
                const bool lengthEnded = r.cullMethod == wem::Sc2RibbonCull::Length;
                const f32 p = lengthEnded ? r.maxLength.initValue : r.lifetime.initValue;
                const auto coarse = [&](const wem::Sc2Variation& w) {
                    const f32 period = edit::Sc2WavePeriod(w.type, w.frequency.initValue);
                    return edit::Sc2WavePeriodic(w.type) && period > 0.0f && p > 0.0f && r.divisions / p * period < 4.0f;
                };
                if (panel.find("-ribbon-waves") != std::string_view::npos)
                    return r.yaw.type != wem::Sc2WaveCurve::None || r.pitch.type != wem::Sc2WaveCurve::None;
                if (panel.find("-spline-cones") != std::string_view::npos) {
                    const wem::Sc2RibbonSplinePoint& sp = r.splinePoints.front();
                    return r.yaw.type != wem::Sc2WaveCurve::None || r.pitch.type != wem::Sc2WaveCurve::None ||
                           sp.yawVariation.type != wem::Sc2WaveCurve::None ||
                           sp.pitchVariation.type != wem::Sc2WaveCurve::None;
                }
                if (panel.find("-ribbon-noise") != std::string_view::npos ||
                    panel.find("-spline-noise") != std::string_view::npos)
                    return r.noiseAmplitude > 0.0f;
                if (panel.find("-ribbon-coarse") != std::string_view::npos)
                    return coarse(r.yaw) || coarse(r.pitch);
                return true;
            };
            // A -shape- shot draws the radius that plays: one no track holds.
            const auto radiusKeyed = [&](u32 n) {
                return panel.find("-shape-") != std::string_view::npos &&
                       edit::PropertyKeyed(session->Document(), session->ModelIndex(), n,
                                           static_cast<u32>(wem::Sc2ParticleProperty::OuterRadius));
            };
            const auto flipbookShows = [&](const wem::Sc2ParticleEmitterPayload& p) {
                const edit::Sc2FlipbookStatus status =
                    edit::Sc2FlipbookOf(session->Document(), session->ModelIndex(), session->Profile(), p);
                return panel.find("-flipbook-unmapped") != std::string_view::npos
                           ? status.grid && !status.mapped && status.layer >= 0
                           : status.Plays();
            };
            u32 pick = wem::kInvalidNode;
            for (const u32 n : effects) {
                const wem::Node& node = tree.nodes[n];
                const auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload);
                const auto* particle = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload);
                const bool fits = trail    ? ribbon && ribbon->splinePoints.empty() && shows(*ribbon)
                                  : spline ? ribbon && !ribbon->splinePoints.empty() && shows(*ribbon)
                                  : field  ? node.kind == wem::NodeKind::ForceField
                                           : particle && particle->isCopy() == copy && !radiusKeyed(n) &&
                                                 ((panel.find("-mesh") == std::string_view::npos &&
                                                   panel.find("-direction-normal") == std::string_view::npos) ||
                                                  particle->emitterShape == wem::Sc2EmitterShape::Mesh) &&
                                                 // X4's: one that launches, a noisy one, one that
                                                 // hits the ground.
                                                 ((panel.find("-direction-") == std::string_view::npos &&
                                                   panel.find("-flight-band") == std::string_view::npos &&
                                                   panel.find("-kill") == std::string_view::npos &&
                                                   panel.find("-look-") == std::string_view::npos) ||
                                                  particle->initialSpeed.initValue != 0.0f) &&
                                                 // X5's: a system that draws models.
                                                 (panel.find("-models") == std::string_view::npos ||
                                                  !particle->models.empty()) &&
                                                 (panel.find("-noise") == std::string_view::npos ||
                                                  particle->noiseAmplitude > 0.0f) &&
                                                 (panel.find("-bounce") == std::string_view::npos ||
                                                  (particle->flags & edit::kSc2CollideTerrain) != 0) &&
                                                 // X6's: a flipbook that plays, or a grid the
                                                 // material leaves unmapped.
                                                 (panel.find("-flipbook") == std::string_view::npos ||
                                                  flipbookShows(*particle)) &&
                                                 // X7's: a system with a family.
                                                 ((panel.find("-family") == std::string_view::npos &&
                                                   panel.find("-lens-children") == std::string_view::npos &&
                                                   panel.find("-lens-collisions") == std::string_view::npos) ||
                                                  particle->collisionSpawn < tree.size() ||
                                                  particle->trailLink < tree.size()) &&
                                                 // X9's: a system that takes a field's channel.
                                                 ((panel.find("-world") == std::string_view::npos &&
                                                   panel.find("-pushed-by") == std::string_view::npos &&
                                                   panel.find("-lens-forces") == std::string_view::npos) ||
                                                  (particle->localForces | particle->worldForces) != 0);
                if (fits && pick == wem::kInvalidNode)
                    pick = n;
            }
            if (const char* name = std::getenv("WDX_EFFECT_NAME"))
                for (const u32 n : effects)
                    if (tree.nodes[n].name == name)
                        pick = n;
            if (pick == wem::kInvalidNode)
                return false;
            session->Selection().Set(pick);
            // -shape-<kind>[-shell] (X2): the system drawn as that shape.
            if (const usize at = panel.find("-shape-"); at != std::string_view::npos && !trail && !spline && !field)
                ShotShape(*session, pick, panel.substr(at + 7),
                          std::max(edit::EffectReach(session->Nodes()->nodes[pick]) / 4.5f, 0.2f));
            // X4's: Direction's rules, Flight's band, Field's three.
            if (!trail && !spline && !field)
                ShotFlight(*session, pick, panel, edit::EffectReach(session->Nodes()->nodes[pick]));
            // -mesh-density, -mesh-pick, -mesh-paint (X3): the sources' view, and
            // Paint with a patch of black painted round the first source corner.
            if (panel.find("-mesh") != std::string_view::npos) {
                edit::EffectViewOptions& view = session->EffectView();
                view.meshView = panel.find("-mesh-density") != std::string_view::npos ? 1 : 0;
                view.meshPick = panel.find("-mesh-pick") != std::string_view::npos;
                view.meshPaint = panel.find("-mesh-paint") != std::string_view::npos;
                const auto& par = std::get<wem::Sc2ParticleEmitterPayload>(session->Nodes()->nodes[pick].payload);
                const wem::Model& model = session->Document().models[session->ModelIndex()];
                const std::vector<edit::SourceFace> faces = edit::SourceFaces(model, par.shapeSections);
                if (view.meshPaint && !faces.empty()) {
                    const wem::Mesh& mesh = model.meshes[faces.front().mesh];
                    const std::span<const Vector3f> rest =
                        mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
                    const Vector3f centre = rest[faces.front().vertex[0]];
                    f32 size = 0.0f;
                    for (const edit::SourceFace& f : faces)
                        if (f.mesh == faces.front().mesh)
                            size = std::max(size, (rest[f.vertex[0]] - centre).length());
                    edit::WeightStroke stroke(*session, pick);
                    std::vector<u32> vertices;
                    std::vector<f32> strength;
                    for (u32 v = 0; v < rest.size(); ++v)
                        if (const f32 d = (rest[v] - centre).length(); d < 0.4f * size) {
                            vertices.push_back(v);
                            strength.push_back(1.0f - d / (0.4f * size));
                        }
                    stroke.Dab(faces.front().mesh, vertices, strength, edit::WeightPaint::Set, 0.0f);
                    stroke.Commit();
                }
            }
            struct ShotTool {
                const char* suffix;
                u32 tool;
            };
            static constexpr ShotTool kTools[] = {
                {"-shape", 0}, {"-spread", 1}, {"-flight", 2}, {"-aim", 3}, {"-ribbon-span", 0}, {"-spline-ribbon", 0},
                // A trail's (X8), after the particle's Flight they end like.
                {"-ribbon-forecast", 0}, {"-ribbon-flight", 1}, {"-ribbon-look", 4},
                // X8b's: Waves and Field; the findings show in every tool.
                {"-ribbon-waves", 2}, {"-ribbon-noise", 5}, {"-ribbon-coarse", 0}, {"-ribbon-edge-on", 0},
                {"-ribbon-sweep", 0}, {"-ribbon-flight-lines", 1},
                // X8c's: a spline's Waves, Look and Field.
                {"-spline-cones", 2}, {"-spline-look", 4}, {"-spline-noise", 5},
                // X4's: a system's Direction, Flight and Field.
                {"-direction-cone", 1}, {"-direction-flat", 1}, {"-direction-radial", 1}, {"-direction-axis", 1},
                {"-direction-random", 1}, {"-direction-normal", 1}, {"-flight-band", 2}, {"-kill", 5},
                {"-noise", 5}, {"-bounce", 5}, {"-models", 4},
            };
            session->EffectView().tool = 0;
            for (const ShotTool& t : kTools)
                if (panel.size() >= std::strlen(t.suffix) &&
                    panel.compare(panel.size() - std::strlen(t.suffix), std::string::npos, t.suffix) == 0)
                    session->EffectView().tool = t.tool;
            // X5's -look-<type>: Look.
            if (panel.find("-look-") != std::string_view::npos)
                session->EffectView().tool = 4;
            // X9's -world: the stage's wind and blast on; -pushed-by: the
            // form's Forcefield rollout, which lists what pushes the system.
            if (panel.find("-world") != std::string_view::npos) {
                session->EffectView().wind = true;
                session->EffectView().blast = true;
            }
            if (panel.find("-pushed-by") != std::string_view::npos)
                nodeInspector_.OpenRolloutForShot("forcefield");
            // X6's -life, -flipbook[-unmapped]: the panel at that pane.
            if (panel.find("-flipbook") != std::string_view::npos)
                effectPanel_.ScrollToSc2PaneForShot(1);
            else if (panel.size() >= 5 && panel.compare(panel.size() - 5, 5, "-life") == 0)
                effectPanel_.ScrollToSc2PaneForShot(2);
            // -lens-*: that lens on, with what reads beside it.
            struct ShotLens {
                const char* name;
                u32 lenses;
            };
            static constexpr ShotLens kLenses[] = {
                {"-lens-paths", edit::kLensPaths},
                {"-lens-age", edit::kLensAge},
                {"-lens-quads", edit::kLensQuads | edit::kLensBounds},
                {"-lens-cells", edit::kLensCells | edit::kLensAge},
                {"-lens-edges", edit::kLensEdges | edit::kLensAge},
                // X7's, a StarCraft II system's.
                {"-lens-births", edit::kLensBirths},
                {"-lens-velocity", edit::kLensVelocity},
                {"-lens-collisions", edit::kLensCollisions},
                {"-lens-draw-order", edit::kLensDrawOrder | edit::kLensQuads},
                {"-lens-children", edit::kLensChildren},
                {"-lens-forces", edit::kLensForces},
            };
            for (const ShotLens& lens : kLenses)
                if (panel.find(lens.name) != std::string_view::npos) {
                    session->EffectView().lenses = lens.lenses;
                    // Particles to read, whatever the clip does at the second shot.
                    session->EffectView().emit = edit::EffectEmit::Always;
                }
            // A trail to read, whatever its Active does at the shot's moment.
            if (trail)
                session->EffectView().emit = edit::EffectEmit::Always;
            session->EffectView().sweep = panel.find("-ribbon-sweep") != std::string_view::npos;
            session->EffectView().flightLines = panel.find("-ribbon-flight-lines") != std::string_view::npos;
            if (const ViewportMenu::Plate plate = ShotPlate(panel); plate != ViewportMenu::Plate::None)
                viewportMenu_.HoldOpenForShot(plate);
            return true;
        }
        u32 pick = effects.front();
        // -ribbon-*, -lens-edges: the model's first ribbon; -corn: its first
        // PopcornFX effect; -prem*: its first PREM.
        const bool corn = panel == "edit-effects-corn";
        const bool prem = panel.rfind("edit-effects-prem", 0) == 0;
        if (panel.find("ribbon") != std::string::npos || panel == "edit-effects-lens-edges" || corn || prem)
            for (auto it = effects.rbegin(); it != effects.rend(); ++it)
                if (session->Document().models[session->ModelIndex()].nodes.nodes[*it].kind ==
                    (corn   ? wem::NodeKind::Wc3CornEmitter
                     : prem ? wem::NodeKind::Wc3ParticleEmitter1
                            : wem::NodeKind::Wc3RibbonEmitter))
                    pick = *it;
        if (corn)
            session->EffectView().lenses = edit::kLensPoints | edit::kLensBounds;
        if (const char* name = std::getenv("WDX_EFFECT_NAME"))
            for (const u32 n : effects)
                if (session->Document().models[session->ModelIndex()].nodes.nodes[n].name == name)
                    pick = n;
        session->Selection().Set(pick);
        // -area, -spread, -flight: that tool up (§5.3); a ribbon's -length;
        // -prem is a PREM's Spread, -prem-flight its Flight; -aim, Aim.
        if (panel == "edit-effects-spread" || panel == "edit-effects-ribbon-length" || panel == "edit-effects-prem")
            session->EffectView().tool = 1;
        else if (panel == "edit-effects-flight" || panel == "edit-effects-keyed" ||
                 panel == "edit-effects-ribbon-fall" || panel == "edit-effects-prem-flight")
            session->EffectView().tool = 2;
        else if (panel == "edit-effects-aim")
            session->EffectView().tool = 3;
        else
            session->EffectView().tool = 0;
        // -siblings, -all: Show ▾ (§3.6).
        if (panel == "edit-effects-siblings")
            session->EffectView().show = edit::EffectShow::Siblings;
        else if (panel == "edit-effects-all")
            session->EffectView().show = edit::EffectShow::All;
        // -ribbon-orbit, -ribbon-hand: that motion (§3.4).
        if (panel == "edit-effects-ribbon-orbit") {
            session->EffectView().motion = edit::EffectMotion::Orbit;
            session->EffectView().motionSet = true;
        } else if (panel == "edit-effects-ribbon-hand") {
            session->EffectView().motion = edit::EffectMotion::Hand;
            session->EffectView().motionSet = true;
        }
        if (panel == "edit-effects-numbers")
            effectPanel_.ScrollToNumbersForShot();
        if (const ViewportMenu::Plate plate = ShotPlate(panel); plate != ViewportMenu::Plate::None)
            viewportMenu_.HoldOpenForShot(plate);
        if (panel == "edit-effects-lens-paths")
            session->EffectView().lenses = edit::kLensPaths | edit::kLensAge;
        else if (panel == "edit-effects-lens-quads")
            session->EffectView().lenses = edit::kLensQuads | edit::kLensCells | edit::kLensBounds;
        else if (panel == "edit-effects-lens-edges")
            session->EffectView().lenses = edit::kLensEdges | edit::kLensAge | edit::kLensRoute;
        // Backdrop ▾ by its index (Auto, Dark, Grey, Checker, Scene).
        if (const char* backdrop = std::getenv("WDX_EFFECT_BACKDROP"))
            session->EffectView().backdrop = static_cast<edit::EffectBackdrop>(
                std::clamp(std::atoi(backdrop), 0, static_cast<int>(edit::EffectBackdrop::Count) - 1));
        return true;
    }
    return std::nullopt;
}

namespace shots {

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    // The Effects workspace, on EDIT_MODE_EFFECTS_PLAN.md's samples: Gul'dan (PRE2
    // on a unit), Arthas's portrait (RIBB on a unit), the Gargoyle (PREM); the
    // knight's CORN; Kael'thas, which holds no effect, for -empty.
    {.name = "edit-effects", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},

    // WDX_EFFECT_BACKDROP: Backdrop's fourth, Checker.
    {.id = "edit-effects-backdrop",
     .name = "edit-effects",
     .model = "$CORPUS/MDL/Guldan/Guldan.mdx",
     .env = "WDX_EFFECT_BACKDROP=3"},
    {.name = "edit-effects-empty"},
    {.name = "edit-effects-spread", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},

    // Spread's latitude dot, at (640, 322) on the still above, dragged down its rim.
    {.id = "edit-effects-spread-drag",
     .name = "edit-effects-spread",
     .args = "--ui-shot-drag 640 322 700 350",
     .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},
    {.name = "edit-effects-flight", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},

    // Flight on a keyed speed: the Winter Mage's staff, which WDX_EFFECT_NAME picks.
    {.name = "edit-effects-keyed",
     .model = "$CORPUS/MDL/Winter Mage/WinterMage.mdx",
     .env = "WDX_EFFECT_NAME=PE_StaffMagic01"},
    {.name = "edit-effects-aim", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},
    {.name = "edit-effects-numbers", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},
    {.name = "edit-effects-siblings", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},
    {.name = "edit-effects-all", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},
    {.name = "edit-effects-curves", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},
    {.name = "edit-effects-lens-paths", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},
    {.name = "edit-effects-lens-quads", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},

    // The bar's plates, which Effects opens itself, with an effect on the stage.
    {.name = "edit-effects-view", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},
    {.name = "edit-effects-shading", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},
    {.name = "edit-effects-show", .model = "$CORPUS/MDL/Guldan/Guldan.mdx"},
    {.name = "edit-effects-lens-edges", .model = "$CORPUS/MDL/arthas_portrait.mdx"},
    {.name = "edit-effects-ribbon-orbit", .model = "$CORPUS/MDL/arthas_portrait.mdx"},

    // WDX_EFFECT_ADVANCE: the same orbit three seconds past the warm start.
    {.id = "edit-effects-ribbon-orbit-later",
     .name = "edit-effects-ribbon-orbit",
     .model = "$CORPUS/MDL/arthas_portrait.mdx",
     .env = "WDX_EFFECT_ADVANCE=3"},
    {.name = "edit-effects-ribbon-hand", .model = "$CORPUS/MDL/arthas_portrait.mdx"},
    {.name = "edit-effects-ribbon-length", .model = "$CORPUS/MDL/arthas_portrait.mdx"},
    {.name = "edit-effects-ribbon-fall", .model = "$CORPUS/MDL/arthas_portrait.mdx"},
    {.name = "edit-effects-prem", .model = "$CORPUS/MDL/Gargoyle/Gargoyle.mdx"},
    {.name = "edit-effects-prem-flight", .model = "$CORPUS/MDL/Gargoyle/Gargoyle.mdx"},
    {.name = "edit-effects-corn",
     .model = "$CORPUS/hero_obsidian_knight.mdx",
     .byEye = "the PopcornFX glow takes another shape in about one run of four"},

    // StarCraft II's (EDIT_MODE_SC2_EFFECTS_PLAN.md: §0.6's samples, the X0-X9
    // shots of §20). The name picks the kind and the tool; tychus = marinetychus.
    {.name = "edit-effects-sc2-shape", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-spread", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-flight", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-aim", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-ribbon-span", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-show", .model = "$SC2/marinetychus.m3"},

    // The kinds no tool's name picks: a PARC and a field. And a trailing @rollout,
    // on a trail, whose form stands high enough in the panel to show it.
    {.name = "edit-effects-sc2-form-copy", .model = "$SC2/specialopsdropship.m3"},
    {.name = "edit-effects-sc2-form-field", .model = "$SC2/sm_terran06cfx.m3"},
    {.name = "edit-effects-sc2-form-ribbon@advanced", .model = "$SC2/ipistolad.m3"},
    {.name = "edit-effects-sc2-lens-paths", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-lens-age", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-lens-quads", .model = "$SC2/marinetychus.m3"},

    // Cells on the fire, whose flipbook plays: tychus's first system has none, and
    // its Cells picture is its Age picture.
    {.name = "edit-effects-sc2-lens-cells",
     .model = "$SC2/marinetychus.m3",
     .env = "WDX_EFFECT_NAME=Object09fire01"},
    {.name = "edit-effects-sc2-ribbon-lens-edges", .model = "$SC2/ipistolad.m3"},

    // X7 on `collide` (vipertongue), X9 on `forces` (sm_terran06cfx).
    {.name = "edit-effects-sc2-lens-births",
     .model = "$SC2/vipertongue.m3",
     .byEye = "the Births lens keeps another set of births each run (1-4 px here, 348 on tychus)"},
    {.name = "edit-effects-sc2-lens-velocity", .model = "$SC2/vipertongue.m3"},
    {.name = "edit-effects-sc2-lens-collisions", .model = "$SC2/vipertongue.m3"},
    {.name = "edit-effects-sc2-lens-draw-order", .model = "$SC2/vipertongue.m3"},
    {.name = "edit-effects-sc2-lens-children", .model = "$SC2/vipertongue.m3"},
    {.name = "edit-effects-sc2-family", .model = "$SC2/vipertongue.m3"},
    {.name = "edit-effects-sc2-world-lens-forces", .model = "$SC2/sm_terran06cfx.m3"},
    {.name = "edit-effects-sc2-pushed-by", .model = "$SC2/sm_terran06cfx.m3"},
    {.name = "edit-effects-sc2-shape-point", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-shape-plane", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-shape-sphere", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-shape-box", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-shape-cylinder", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-shape-disc", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-shape-spline", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-shape-box-shell", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-shape-sphere-shell", .model = "$SC2/marinetychus.m3"},

    // X3's mesh emitter: `adjutant` stands in for the Heroes moonwell, not in $SC2.
    {.name = "edit-effects-sc2-mesh-density", .model = "$SC2/smx1_zergadjutant.m3"},
    {.name = "edit-effects-sc2-mesh-pick", .model = "$SC2/smx1_zergadjutant.m3"},
    {.name = "edit-effects-sc2-mesh-paint", .model = "$SC2/smx1_zergadjutant.m3"},
    {.name = "edit-effects-sc2-direction-cone", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-direction-flat", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-direction-radial", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-direction-axis", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-direction-random", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-direction-normal", .model = "$SC2/smx1_zergadjutant.m3"},
    {.name = "edit-effects-sc2-flight-band", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-kill", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-noise", .model = "$SC2/sm_terran05fx.m3"},
    {.name = "edit-effects-sc2-bounce", .model = "$SC2/vipertongue.m3"},
    {.name = "edit-effects-sc2-look-billboard", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-look-tail", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-look-travel", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-look-world", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-look-axis", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-look-terraindir", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-look-terrain", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-look-emitter", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-look-physics", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-look-pinned", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-look-trail", .model = "$SC2/marinetychus.m3"},
    {.name = "edit-effects-sc2-models", .model = "$SC2/smx1_droppodkorhalset.m3"},
    {.name = "edit-effects-sc2-life", .model = "$SC2/war3_levelupcaster.m3"},
    {.name = "edit-effects-sc2-flipbook", .model = "$SC2/sm_terran07fx_smoke.m3"},

    // §20 X6 took it on `bubba`, not in $SC2; the viper tongue's grid is unmapped too.
    {.name = "edit-effects-sc2-flipbook-unmapped", .model = "$SC2/vipertongue.m3"},

    // §20 X8 took the forecast on the pistol, which is -ribbon-edge-on's picture
    // too (both Shape, the same trail): the corruptor's, technique 3, instead.
    {.name = "edit-effects-sc2-ribbon-forecast", .model = "$SC2/corruptor_stetmann_coop.m3"},
    {.name = "edit-effects-sc2-ribbon-look", .model = "$SC2/lurker_stetmann_coop_burrowcharge.m3"},
    {.name = "edit-effects-sc2-ribbon-flight", .model = "$SC2/vespenegeyser.m3"},

    // Waves: kerrigan's crests and rulers, and the pistol's random waves as a fan.
    {.name = "edit-effects-sc2-ribbon-waves", .model = "$SC2/smx1_kerriganupgradebackground.m3"},
    {.id = "edit-effects-sc2-ribbon-waves-fan",
     .name = "edit-effects-sc2-ribbon-waves",
     .model = "$SC2/ipistolad.m3"},
    {.name = "edit-effects-sc2-ribbon-sweep", .model = "$SC2/smx1_kerriganupgradebackground.m3"},
    {.name = "edit-effects-sc2-ribbon-flight-lines",
     .model = "$SC2/smx1_kerriganupgradebackground.m3"},
    {.name = "edit-effects-sc2-ribbon-noise", .model = "$SC2/smx1_kerriganupgradebackground.m3"},
    {.name = "edit-effects-sc2-ribbon-edge-on", .model = "$SC2/ipistolad.m3"},
    {.name = "edit-effects-sc2-ribbon-coarse", .model = "$SC2/war3_levelupcaster.m3"},
    {.name = "edit-effects-sc2-spline-ribbon", .model = "$SC2/odinwrecked.m3"},
    {.name = "edit-effects-sc2-spline-cones", .model = "$SC2/disruptorbeam.m3"},
    {.name = "edit-effects-sc2-spline-look", .model = "$SC2/disruptorbeam.m3"},
    {.name = "edit-effects-sc2-spline-noise", .model = "$SC2/electrical_arcs_protoss.m3"},
};

} // namespace

const ShotScenario kEffectsShots{"effects", kRows};

} // namespace shots

} // namespace whiteout::flakes
