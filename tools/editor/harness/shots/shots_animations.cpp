// The Animations workspace's shot scenarios, with its tools': the TVAnim Editor
// and the Curve Editor. A friend of its module and of the timeline.

#include "harness/shots/shot_host.h"
#include "edit/auto_ik.h"
#include "edit/transform_options.h"
#include "harness/shots/shot_table.h"
#include "harness/shots/shots_common.h"

#include "app/viewer_app.h"
#include "edit/anim_channels.h"
#include "edit/anim_edits.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/ik_goals.h"
#include "edit/material_edits.h"
#include "edit/node_commands.h"
#include "edit/node_filter.h"
#include "edit/texture_sets.h"
#include "edit/timeline_state.h"
#include "edit/tvanim_state.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/services/animation_manager.h"
#include "ui/services/create_key_dialog.h"
#include "ui/services/curve_editor.h"
#include "ui/services/curve_tree.h"
#include "ui/services/curve_window.h"
#include "ui/services/key_properties.h"
#include "ui/services/node_wheel.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/workspaces/animations/animation_timeline.h"
#include "ui/workspaces/animations/animations_workspace.h"
#include "ui/workspaces/animations/tvanim_window.h"

#include <imgui.h>
#include <whiteout/models/wem/anim/rests.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using shots::ConstrainForShot;

namespace shots {

/// What AnimationsWorkspace and its timeline name a friend.
struct AnimationsShots {
    static bool Open(const ShotHost& host, std::string_view panel);

private:
    /// The workspace's own, with the Curve Editor's on it.
    static bool Animations(const ShotHost& host, std::string_view panel);
    /// The TVAnim Editor's (EDIT_MODE_TVANIM_PLAN.md TV2).
    static bool TvAnim(const ShotHost& host, std::string_view panel);
    /// The `edit-curves*` shots: @p stand is the clip on the timeline and @p best
    /// the node with the most transform keys in it.
    static bool Curves(const ShotHost& host, std::string_view panel, u32 stand, u32 best);
    /// The `edit-anim-keys` shot (§14, A7): the first half's columns selected,
    /// and the timeline's context menu held open on the first of them.
    static void OpenKeys(AnimationTimeline& bar);
};

} // namespace shots

namespace {

AnimationsWorkspace& AnimationsOf(const shots::ShotHost& host) {
    return static_cast<AnimationsWorkspace&>(host.Module(Workspace::Animations));
}

} // namespace

// The TVAnim Editor's names, then the rest of the workspace's.
bool shots::AnimationsShots::Open(const ShotHost& host, std::string_view panel) {
    if (panel.rfind("edit-tvanim", 0) == 0)
        return TvAnim(host, panel);
    return Animations(host, panel);
}

// The Animations workspace (EDIT_MODE_ANIMATIONS_DESIGN.md §14, A7): the
// model in its Stand at 40 % and at 0 — two POSES, not two labels, because a
// correct picture of a frozen model passes every other check — Manage
// Animations with Stand's row selected, and a model with no animations.
// `edit-anim` holds the Rotate gizmo, which must sit on the POSED node.
// `-keys` selects the first half's columns and holds the context menu open
// on them; `-keyprops` makes the node's busiest channel TCB and opens Key
// Properties on its second key.
// `edit-anim-panel` is the right panel (EDIT_MODE_CURVE_EDITOR_DESIGN.md
// §16, C8) at 40 % of Stand, on the model's first light — a Reforged
// building's keyed one — or, on a model with none, on the busiest bone,
// where the panel says a bone has no visibility.
// The Curve Editor's, all at 40 % of Stand: `edit-curves-track` is a track
// window on the busiest bone's rotation, its second key selected and open
// in Key Properties, so the two can be compared; `edit-curves-rest` a
// track Stand does not key (its rest line) and, where the model has one,
// a track keyed in a global loop (its note); `edit-curves` the tool window
// following the busiest bone, the tree searched for its name, and its
// translation's first three keys selected with their handles (made Hermite
// when they are not); `edit-curves-normalized` the first light's intensity
// and colour together, normalized.
bool shots::AnimationsShots::Animations(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    AnimationsWorkspace& ws = AnimationsOf(host);
    const bool curves = panel == "edit-curves-track" || panel == "edit-curves-rest" || panel == "edit-curves" ||
                        panel == "edit-curves-normalized" || panel == "edit-curves-filters" ||
                        panel == "edit-curves-visibility" || panel == "edit-curves-visibility-multi" ||
                        panel == "edit-curves-default" || panel == "edit-curves-clear" ||
                        panel == "edit-curves-texture";
    if (panel == "edit-anim" || panel == "edit-anim-move" || panel == "edit-anim-start" || panel == "edit-anim-dialog" ||
        panel == "edit-anim-dialog-multi" ||
        panel == "edit-anim-empty" || panel == "edit-anim-keys" || panel == "edit-anim-keyprops" ||
        panel == "edit-anim-panel" || panel == "edit-anim-trail" || panel == "edit-anim-frames" ||
        panel == "edit-anim-fold" ||
        panel == "edit-anim-wheel-pose" || panel.rfind("edit-anim-auto-ik", 0) == 0 ||
        panel == "edit-anim-ik-panel" || panel == "edit-anim-ik-spline" || panel == "edit-anim-ik-aim" ||
        panel == "edit-anim-createkey" || panel == "edit-anim-multicopy" || panel == "edit-anim-new" ||
        panel == "edit-anim-constraint" || panel == "edit-anim-event" || panel == "edit-curves-event" ||
        panel == "edit-preview-constraint" || curves) {
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Animations);
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        const u32 model = session->ModelIndex();
        if (panel == "edit-anim-empty") {
            // No shipped model with a mesh lacks animations, so the buffer is
            // emptied of its clips, each one Delete, and the actor rebuilt.
            for (u32 c = static_cast<u32>(session->Document().clips.size()); c-- > 0;)
                if (session->Document().clips[c].model == model)
                    session->Commit(edit::RemoveClip(session->Document(), model, c));
            return app.Edit().Apply();
        }
        const wem::Document& document = session->Document();
        const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
        if (clips.animations.empty())
            return false;
        u32 stand = clips.animations.front();
        for (const u32 c : clips.animations) {
            if (document.clips[c].name.rfind("Stand", 0) == 0) {
                stand = c;
                break;
            }
        }
        // The trail wants a clip that GOES somewhere: an idle's path is a dot.
        const bool trail = panel == "edit-anim-trail";
        if (trail) {
            for (const char* moving : {"Attack", "Walk"}) {
                const auto found = std::find_if(clips.animations.begin(), clips.animations.end(),
                                                [&](u32 c) {
                                                    return document.clips[c].name.rfind(moving, 0) == 0;
                                                });
                if (found != clips.animations.end()) {
                    stand = *found;
                    break;
                }
            }
        }
        // WDX_ANIM_CLIP names the animation instead, by how its name starts:
        // one an effect emits in, for the timeline's replay of it.
        if (const char* named = std::getenv("WDX_ANIM_CLIP"); named && *named) {
            for (const u32 c : clips.animations) {
                if (document.clips[c].name.rfind(named, 0) == 0) {
                    stand = c;
                    break;
                }
            }
        }
        app.Edit().SetTimelineClip(stand);
        if (panel == "edit-anim-constraint") {
            // The same constraint as in Nodes, played: Stand, part way in.
            app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
            return ConstrainForShot(*session);
        }
        // The IK section (EDIT_MODE_LIMB_IK_DESIGN.md §3.2) on the first leg's
        // End the rig names, IK put on there and fitted in Stand, 40 % in.
        if (panel == "edit-anim-ik-panel") {
            app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
            wem::Document& owner = session->Document();
            const wem::NodeTree& tree = owner.models[model].nodes;
            for (u32 n = 0; n < tree.size(); ++n) {
                const wem::NodeRig& rig = tree.nodes[n].rig;
                if (rig.limb != wem::RigLimb::Leg || rig.role != wem::RigRole::End || !edit::LimbOf(tree, n))
                    continue;
                if (!session->Commit(
                        edit::AddIkForLimb(owner, model, n, i18n::tr("stages.goal"), i18n::tr("ik.pole_name"))))
                    return false;
                const std::vector<u32> made = edit::IkStagesOf(owner, model, n);
                if (made.empty())
                    return false;
                session->Commit(edit::FitIkGoals(owner, model, std::span<const u32>(&made.back(), 1),
                                                 std::span<const u32>(&stand, 1), {}));
                session->Selection().Set(n);
                return true;
            }
            return false;
        }
        // The same section on a chain held along its length
        // (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.5): the first tip *Add IK* makes
        // a Spline stage for, a tail's or a cape's; and on the head, made to
        // look at a target (§6.3). Each fitted in Stand, 40 % in.
        if (panel == "edit-anim-ik-spline" || panel == "edit-anim-ik-aim") {
            app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
            wem::Document& owner = session->Document();
            const bool aim = panel == "edit-anim-ik-aim";
            const u32 count = owner.models[model].nodes.size();
            for (u32 n = 0; n < count; ++n) {
                if (aim) {
                    if (owner.models[model].nodes.nodes[n].rig.role != wem::RigRole::Head ||
                        !session->Commit(edit::AddAim(owner, model, n, i18n::tr("ik.aim.target_name"))))
                        continue;
                } else {
                    // On a copy first: only a run long enough gets a Spline.
                    if (!edit::CanAddIk(owner, model, n))
                        continue;
                    wem::Document scratch = owner;
                    if (edit::AddIkForLimb(scratch, model, n, "goal", "pole").empty())
                        continue;
                    const std::vector<u32> tried = edit::IkStagesOf(scratch, model, n);
                    if (tried.empty() || scratch.models[model].poseStages[tried.back()].kind != wem::StageKind::SplineIk)
                        continue;
                    if (!session->Commit(
                            edit::AddIkForLimb(owner, model, n, i18n::tr("stages.goal"), i18n::tr("ik.pole_name"))))
                        return false;
                }
                const std::vector<u32> made = edit::IkStagesOf(owner, model, n);
                if (made.empty())
                    return false;
                session->Commit(edit::FitIkGoals(owner, model, std::span<const u32>(&made.back(), 1),
                                                 std::span<const u32>(&stand, 1), {}));
                session->Selection().Set(n);
                return true;
            }
            return false;
        }
        if (panel == "edit-preview-constraint") {
            // Played by the actor alone, the stages baked into its tracks.
            if (!ConstrainForShot(*session))
                return false;
            app.Edit().SetWorkspace(Workspace::Preview);
            return true;
        }
        if (panel == "edit-anim-dialog") {
            ws.animationManager_.OpenForShot(stand);
            return true;
        }
        if (panel == "edit-anim-dialog-multi") {
            // Three rows picked, Stand's fields showing, on Repeat.
            std::vector<u32> picks;
            for (const u32 c : clips.animations)
                if (c != stand && picks.size() < 2)
                    picks.push_back(c);
            picks.push_back(stand);
            ws.animationManager_.PickForShot(std::move(picks), edit::DurationMode::Repeat);
            return true;
        }
        if (panel == "edit-anim-new") {
            ws.animationManager_.OpenNewForShot();
            return true;
        }
        if (panel == "edit-anim" || panel == "edit-anim-move" || trail) {
            // 40 % in, or at WDX_ANIM_MS.
            const char* at = std::getenv("WDX_ANIM_MS");
            app.Edit().SeekTimeline(at && *at ? static_cast<u32>(std::max(std::atoi(at), 0))
                                              : edit::ClipMs(document.clips[stand]) * 2 / 5);
            session->Gizmo().tool =
                panel == "edit-anim-move" ? edit::TransformTool::Move : edit::TransformTool::Rotate;
        }
        if (panel == "edit-anim-panel") {
            app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
            if (const wem::NodeTree* nodes = session->Nodes()) {
                for (u32 n = 0; n < nodes->size(); ++n) {
                    if (nodes->nodes[n].kind == wem::NodeKind::Light) {
                        session->Selection().Set(n);
                        return true;
                    }
                }
            }
        }
        // `edit-anim-event`: the right panel on the first event object no
        // animation fires, else on the first there is; `edit-curves-event` its
        // Events track in a track window, the Add tool armed.
        if (panel == "edit-anim-event" || panel == "edit-curves-event") {
            app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
            const wem::NodeTree* nodes = session->Nodes();
            u32 event = wem::kInvalidNode;
            for (u32 n = 0; nodes && n < nodes->size(); ++n) {
                if (nodes->nodes[n].kind != wem::NodeKind::Event)
                    continue;
                bool fires = false;
                for (u32 c = 0; c < document.clips.size() && !fires; ++c)
                    fires = document.clips[c].model == model && !edit::EventTimes(document, c, n).empty();
                if (event == wem::kInvalidNode || !fires)
                    event = n;
                if (!fires)
                    break;
            }
            if (event == wem::kInvalidNode)
                return false;
            session->Selection().Set(event);
            if (panel == "edit-curves-event") {
                const std::optional<edit::TrackRow> row = edit::EventTrack(document, model, event);
                if (!row)
                    return false;
                ws.curveEditor_.OpenTrack(*row);
                if (CurveWindow* window = ws.curveEditor_.TrackWindow(row->target))
                    window->AddForShot();
            }
            return true;
        }
        // The node with the most transform keys in Stand, so the track bar has
        // columns to show.
        const wem::NodeTree* tree = session->Nodes();
        u32 best = wem::kInvalidNode;
        usize most = 0;
        for (u32 n = 0; tree && n < tree->size(); ++n) {
            // The trail's two want a joint above them; a root has none.
            if (trail && tree->nodes[n].parent >= tree->size())
                continue;
            const u32 one[] = {n};
            const usize keys = edit::BuildTrackColumns(document, model, stand, one, edit::kTrsAll).size();
            if (keys > most) {
                most = keys;
                best = n;
            }
        }
        // WDX_ANIM_NODE names the node instead, by how its name starts.
        if (const char* named = std::getenv("WDX_ANIM_NODE"); named && *named)
            for (u32 n = 0; tree && n < tree->size(); ++n)
                if (tree->nodes[n].name.rfind(named, 0) == 0) {
                    best = n;
                    break;
                }
        if (best != wem::kInvalidNode)
            session->Selection().Set(best);
        // And the node it hangs off, so two trails are in the picture: the
        // limb and the joint that swings it (EDIT_MODE_READABILITY_DESIGN.md
        // §10.2). Added under the primary, which stays where the gizmo is.
        if (trail && best != wem::kInvalidNode && tree->nodes[best].parent < tree->size()) {
            session->Selection().Set(tree->nodes[best].parent);
            session->Selection().Add(best);
            // And a ghost of the keys either side (§10.4), so one picture holds
            // every posing aid there is.
            edit::SetGhostPoses(session->View(), 1);
        }
        if (curves)
            return Curves(host, panel, stand, best);
        // Auto IK live under Move (EDIT_MODE_AUTO_IK_DESIGN.md §4), on the
        // first leg's End (`-reach`), its knee (`-swivel`) or the Body
        // (`-body`), for `--ui-shot-drag` from that node's marker and
        // `--ui-shot-pointer` over it for the hover plate.
        if (panel.rfind("edit-anim-auto-ik", 0) == 0) {
            const std::string which(panel.substr(std::string_view("edit-anim-auto-ik").size()));
            for (u32 n = 0; tree && n < tree->size(); ++n) {
                const wem::NodeRig& rig = tree->nodes[n].rig;
                const bool leg = rig.limb == wem::RigLimb::Leg && edit::LimbOf(*tree, n).has_value();
                const bool fits = which == "-reach"    ? leg && rig.role == wem::RigRole::End
                                  : which == "-swivel" ? leg && rig.role == wem::RigRole::Lower
                                                       : rig.role == wem::RigRole::Body &&
                                                             tree->nodes[n].parent >= tree->size();
                if (fits) {
                    session->Selection().Set(n);
                    session->Gizmo().tool = edit::TransformTool::Move;
                    session->Gizmo().autoIk = true;
                    return true;
                }
            }
            return false;
        }
        // §10.7: Copy Key over the busiest node, Mirror on, its source ghost
        // standing beside the pose there now.
        if (panel == "edit-anim-createkey") {
            if (best == wem::kInvalidNode)
                return false;
            ws.createKey_.OpenForShot();
            return true;
        }
        // And Multicopy Keys, its list ticked.
        if (panel == "edit-anim-multicopy") {
            if (best == wem::kInvalidNode)
                return false;
            ws.createKey_.OpenManyForShot();
            return true;
        }
        // §11.2: Ring A in this workspace, with the slot Copy holds in Nodes
        // opened on Pose.
        if (panel == "edit-anim-wheel-pose") {
            if (best == wem::kInvalidNode)
                return false;
            ws.nodeWheel_.HoldOpenForShot(NodeWheel::ShotSubmenu::Pose);
            return true;
        }
        if (panel == "edit-anim-frames") {
            // Every node: the densest track bar the model has, ruled in frames.
            for (u32 n = 0; tree && n < tree->size(); ++n)
                session->Selection().Add(n);
            session->Timeline().scale = edit::TimeScale::Fps30;
            return best != wem::kInvalidNode;
        }
        if (panel == "edit-anim-keys") {
            OpenKeys(ws.timeline_);
            return best != wem::kInvalidNode;
        }
        if (panel == "edit-anim-fold") {
            // Wants `--ui-shot-width` narrow enough that the row has folded.
            ws.timeline_.shotHoldMore_ = true;
            return best != wem::kInvalidNode;
        }
        if (panel == "edit-anim-keyprops") {
            if (best == wem::kInvalidNode)
                return false;
            // The channel of that node with the most keys in Stand.
            const wem::AnimChannel* busiest = nullptr;
            usize most = 0;
            for (const u8 kind : {edit::kTrsTranslation, edit::kTrsRotation, edit::kTrsScale}) {
                const wem::AnimChannel* channel = edit::TrsChannel(document.models[model], best, kind);
                const usize keys = channel ? edit::KeyTimes(document, stand, channel->id).size() : 0;
                if (keys > most) {
                    most = keys;
                    busiest = channel;
                }
            }
            if (!busiest || most < 2)
                return false;
            const u32 channel = busiest->id;
            if (!session->Commit(edit::SetController(session->Document(), model, channel, edit::Controller::Tcb)))
                return false;
            const std::vector<u32> times = edit::KeyTimes(session->Document(), stand, channel);
            if (times.size() < 2)
                return false;
            ws.keyProperties_.Open({channel, times[1]});
            return true;
        }
        return true;
    }
    return false;
}

// The TVAnim Editor (EDIT_MODE_TVANIM_PLAN.md TV2), at 40 % of Stand on the
// first textured layer some mesh wears. `edit-tvanim` has the texture
// animation added, all of the gizmo on its box, for a --ui-shot-drag from a
// handle; `-turned` the same under Rotate's ring; `-empty` the layer as it
// came, with the notice that offers Add; `-ribbon` that with the Animation
// group's drop-down held open, which at 1280 is the one it shares with Tools.
// `-loop` is the first layer whose texture animation runs on a global loop, on
// that loop's own timeline at its last frame, or at WDX_ANIM_MS.
bool shots::AnimationsShots::TvAnim(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    AnimationsWorkspace& ws = AnimationsOf(host);
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Animations);
    edit::EditSession* session = app.Edit().Session();
    const edit::TvGame* game = session ? edit::TvGameOf(session->Profile()) : nullptr;
    if (!game)
        return false;
    wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    if (panel == "edit-tvanim-loop") {
        for (u32 s = 0; s < document.models[model].materialSlots.size(); ++s)
            for (const edit::TvLayer& layer : game->layers(document, model, session->Profile(), s)) {
                const edit::TvSubject subject =
                    edit::ResolveTvSubject(document, model, *game, session->Profile(), s, layer.ordinal);
                if (!subject.HasFeature())
                    continue;
                for (const edit::TrackRow& row : subject.rows) {
                    const wem::Clip* owner =
                        row.channel != edit::kNoChannel ? wem::ClockOwner(document, model, row.channel) : nullptr;
                    if (!owner || !edit::IsGlobalLoop(*owner))
                        continue;
                    const char* at = std::getenv("WDX_ANIM_MS");
                    app.Edit().SetTimelineClip(static_cast<u32>(owner - document.clips.data()));
                    app.Edit().SeekTimeline(at && *at ? static_cast<u32>(std::max(std::atoi(at), 0))
                                                      : edit::ClipMs(*owner));
                    ws.ctx_.OpenTvAnim(s, layer.ordinal);
                    session->State<edit::TvAnimState>().gizmo = edit::TvGizmoMode::All;
                    ws.tvAnim_.Frame();
                    return true;
                }
            }
        return false;
    }
    // A drawn layer with no texture animation yet, else (a StarCraft II import,
    // whose every layer has one) the first drawn layer.
    u32 slot = wem::kInvalidIndex;
    u32 ordinal = wem::kInvalidIndex;
    bool has = false;
    for (u32 s = 0; s < document.models[model].materialSlots.size() && (slot == wem::kInvalidIndex || has); ++s)
        for (const edit::TvLayer& layer : game->layers(document, model, session->Profile(), s)) {
            const edit::TvSubject subject =
                edit::ResolveTvSubject(document, model, *game, session->Profile(), s, layer.ordinal);
            if (subject.refusal != edit::TvRefusal::None || subject.meshes.empty() ||
                (subject.HasFeature() && slot != wem::kInvalidIndex))
                continue;
            slot = s;
            ordinal = layer.ordinal;
            has = subject.HasFeature();
            if (!has)
                break;
        }
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    if (slot == wem::kInvalidIndex || clips.animations.empty())
        return false;
    u32 stand = clips.animations.front();
    for (const u32 c : clips.animations)
        if (document.clips[c].name.rfind("Stand", 0) == 0) {
            stand = c;
            break;
        }
    app.Edit().SetTimelineClip(stand);
    app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
    const bool ribbon = panel == "edit-tvanim-ribbon";
    if (panel != "edit-tvanim-empty" && !ribbon && !has)
        session->Commit(edit::AddTextureAnimation(document, model, session->Profile(), slot, ordinal));
    ws.ctx_.OpenTvAnim(slot, ordinal);
    session->State<edit::TvAnimState>().gizmo =
        panel == "edit-tvanim-turned" ? edit::TvGizmoMode::Rotate : edit::TvGizmoMode::All;
    ws.tvAnim_.Frame();
    if (ribbon)
        ui::HoldGroupOpen(i18n::tr("ribbon.group.animation"));
    return panel == "edit-tvanim" || panel == "edit-tvanim-turned" || panel == "edit-tvanim-empty" || ribbon;
}

bool shots::AnimationsShots::Curves(const ShotHost& host, std::string_view panel, u32 stand, u32 best) {
    ViewerApp& app = host.app;
    AnimationsWorkspace& ws = AnimationsOf(host);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
    const auto keys = [&](const wem::AnimChannel* channel) {
        return channel ? edit::KeyTimes(document, stand, channel->id).size() : usize{0};
    };

    if (panel == "edit-curves-track") {
        if (best == wem::kInvalidNode)
            return false;
        // The rotation when it has keys to compare, else the busiest channel.
        const wem::AnimChannel* channel = nullptr;
        for (const u8 kind : {edit::kTrsRotation, edit::kTrsTranslation, edit::kTrsScale}) {
            const wem::AnimChannel* candidate = edit::TrsChannel(document.models[model], best, kind);
            if (keys(candidate) >= 3 && (!channel || kind == edit::kTrsRotation))
                channel = candidate;
            if (channel)
                break;
        }
        if (!channel)
            return false;
        const edit::TrackRow row = edit::RowOfChannel(document, model, *channel);
        ws.curveEditor_.OpenTrack(row);
        CurveWindow* window = ws.curveEditor_.TrackWindow(row.target);
        if (!window)
            return false;
        window->SelectForShot(row.target, 1, 1);
        ws.keyProperties_.Open({channel->id, edit::KeyTimes(document, stand, channel->id)[1]});
        return true;
    }

    // `edit-curves-clear`: Delete All Keys asked of the busiest bone's first
    // keyed transform.
    if (panel == "edit-curves-clear") {
        if (best == wem::kInvalidNode)
            return false;
        for (const u8 kind : {edit::kTrsTranslation, edit::kTrsRotation, edit::kTrsScale}) {
            const wem::AnimChannel* channel = edit::TrsChannel(document.models[model], best, kind);
            if (keys(channel) == 0)
                continue;
            const edit::TrackRow row = edit::RowOfChannel(document, model, *channel);
            ws.curveEditor_.OpenTrack(row);
            CurveWindow* window = ws.curveEditor_.TrackWindow(row.target);
            if (!window)
                return false;
            window->ClearForShot(row);
            return true;
        }
        return false;
    }

    if (panel == "edit-curves-rest") {
        // A track Stand does not key and could: the busiest bone's first, else
        // any node's.
        const wem::NodeTree* tree = session->Nodes();
        std::optional<edit::TrackRow> rest;
        const auto look = [&](u32 node) {
            for (const edit::TrackRow& row : edit::NodeTracks(document, model, node)) {
                const wem::AnimChannel* channel = edit::FindChannel(document.models[model], row.target);
                const wem::SubTrack* track = channel ? edit::FindSubTrack(document.clips[stand], channel->id) : nullptr;
                if ((!track || track->times.empty()) &&
                    edit::CanKeyTrack(document, model, stand, row.target).ok() &&
                    track_ui::KeyRefusal(*session, row).empty()) {
                    rest = row;
                    return;
                }
            }
        };
        if (best != wem::kInvalidNode)
            look(best);
        for (u32 n = 0; !rest && tree && n < tree->size(); ++n)
            look(n);
        if (!rest)
            return false;
        ws.curveEditor_.OpenTrack(*rest);
        // And a track on a global loop's clock, where the model keys one.
        for (const u32 loop : edit::ListTimelineClips(document, model).globalLoops) {
            for (const wem::SubTrackContainer& container : document.clips[loop].containers) {
                for (const wem::SubTrack& track : container.subTracks) {
                    const wem::AnimChannel* channel = document.models[model].animChannels.find(track.channel);
                    if (!channel || track.times.empty())
                        continue;
                    // Under the first, so both can be seen.
                    const edit::TrackRow row = edit::RowOfChannel(document, model, *channel);
                    ws.curveEditor_.OpenTrack(row);
                    if (CurveWindow* window = ws.curveEditor_.TrackWindow(row.target))
                        window->PlaceForShot(ImVec2(ui::kCurveTrackWindowWidth * 0.55f,
                                                    ui::kCurveTrackWindowHeight + ImGui::GetFrameHeight() * 2.0f));
                    return true;
                }
            }
        }
        return true;
    }

    // `edit-curves-filters`: the tool window's tree on every node, nested,
    // listing rotations alone and leaving helpers out, so a helper with a bone
    // under it is listed dimmed.
    if (panel == "edit-curves-filters") {
        ws.curveEditor_.OpenTool({}, false);
        CurveWindow* tool = ws.curveEditor_.ToolWindow();
        if (!tool)
            return false;
        tool->Tree()->SetFollowSelection(false);
        tool->Tree()->SetFiltersForShot(CurveTree::kRotation,
                                        edit::kAllNodeFamilies & ~edit::NodeFamilyBit(edit::NodeFamily::Helper), false);
        // The busiest bone's rotation in the graph, its row revealed.
        std::vector<edit::TrackRow> rows;
        if (best != wem::kInvalidNode)
            for (const edit::TrackRow& row : edit::NodeTracks(document, model, best))
                if (row.target.channel == wem::Channel::Rotation)
                    rows.push_back(row);
        tool->Tree()->Select(rows);
        return true;
    }

    // `edit-curves-texture`: a layer's texture track in a track window on the
    // clock its keys run on, a global loop's included, its second key selected:
    // the key bar's texture, picked by name from the layer's set. A model that
    // keys none gets a keyed set on its first geoset's material.
    if (panel == "edit-curves-texture") {
        const wem::Model& source = document.models[model];
        const wem::AnimChannel* channel = nullptr;
        for (const wem::AnimChannel& each : source.animChannels.channels)
            if (!channel && edit::IsTextureTrack(each.target, each.valueType) &&
                each.target.material.profile == session->Profile() && wem::ClockOwner(document, model, each.id))
                channel = &each;
        u32 clip = stand;
        if (channel) {
            clip = static_cast<u32>(wem::ClockOwner(document, model, channel->id) - document.clips.data());
        } else {
            if (source.meshes.empty() || source.meshes[0].sections.empty() || document.textures.size() < 2)
                return false;
            const wem::TrackTarget target =
                edit::TextureTrack(session->Profile(), source.meshes[0].sections[0].materialSlot, 0, 0);
            session->Commit(edit::AnimateTrack(document, model, stand, target, wem::geom::AttrType::U32,
                                               edit::Controller::Step));
            const edit::AnimCapture capture = edit::CaptureClips(
                document, model, edit::ClipsForTrack(document, model, stand, target, wem::geom::AttrType::U32));
            const u32 texture = 1;
            const std::span<const u8> value(reinterpret_cast<const u8*>(&texture), sizeof(texture));
            edit::WriteTrackKey(document, model, stand, target, wem::geom::AttrType::U32,
                                edit::ClipMs(document.clips[stand]) / 2, value, value);
            session->Commit(edit::DiffClips(document, model, capture));
            channel = edit::FindChannel(document.models[model], target);
        }
        if (!channel)
            return false;
        app.Edit().SetTimelineClip(clip);
        const edit::TrackRow row = edit::RowOfChannel(document, model, *channel);
        ws.curveEditor_.OpenTrack(row);
        CurveWindow* window = ws.curveEditor_.TrackWindow(row.target);
        if (!window)
            return false;
        const wem::SubTrack* track = edit::FindSubTrack(document.clips[clip], channel->id);
        window->SelectForShot(row.target, track && track->times.size() > 1 ? 1 : 0, 1);
        return true;
    }

    // `edit-curves-visibility`: the first visibility Stand keys, in a track
    // window on its first key — the key bar's box and number — and `-multi`
    // on its first two, which take one value together.
    // `edit-curves-default`: the first visibility's Set Default Value, keyed
    // or not, asked of the animations named "stand".
    if (panel == "edit-curves-visibility" || panel == "edit-curves-visibility-multi" ||
        panel == "edit-curves-default") {
        const usize count = panel == "edit-curves-default" ? 0 : panel == "edit-curves-visibility" ? 1 : 2;
        const wem::NodeTree* nodes = session->Nodes();
        for (u32 n = 0; nodes && n < nodes->size(); ++n) {
            for (const edit::TrackRow& row : edit::NodeTracks(document, model, n)) {
                if (row.target.channel != wem::Channel::Visibility ||
                    keys(edit::FindChannel(document.models[model], row.target)) < count)
                    continue;
                ws.curveEditor_.OpenTrack(row);
                CurveWindow* window = ws.curveEditor_.TrackWindow(row.target);
                if (!window)
                    return false;
                if (panel == "edit-curves-default")
                    window->DefaultForShot(*session, row, "stand");
                else
                    window->SelectForShot(row.target, 0, count);
                return true;
            }
        }
        return false;
    }

    if (panel == "edit-curves") {
        if (best == wem::kInvalidNode)
            return false;
        // Handles are drawn on Hermite and Bezier keys: the translation made
        // Hermite when it is not one of them.
        const wem::AnimChannel* channel = edit::TrsChannel(document.models[model], best, edit::kTrsTranslation);
        if (keys(channel) < 3)
            return false;
        const edit::Controller controller = edit::ControllerOf(document, model, *channel);
        if (controller != edit::Controller::Hermite && controller != edit::Controller::Bezier &&
            !session->Commit(edit::SetController(document, model, channel->id, edit::Controller::Hermite)))
            return false;
        ws.curveEditor_.OpenTool({}, true);
        CurveWindow* tool = ws.curveEditor_.ToolWindow();
        if (!tool)
            return false;
        const wem::Node& node = session->Nodes()->nodes[best];
        tool->Tree()->SetSearch(node.name);
        tool->SelectForShot(edit::TrsTarget(best, edit::kTrsTranslation), 0, 3, true);
        return true;
    }

    // `edit-curves-normalized`: the first light's intensity and colour.
    const wem::NodeTree* tree = session->Nodes();
    for (u32 n = 0; tree && n < tree->size(); ++n) {
        if (tree->nodes[n].kind != wem::NodeKind::Light)
            continue;
        std::vector<edit::TrackRow> rows;
        for (const edit::TrackRow& row : edit::NodeTracks(document, model, n))
            if ((row.target.channel == wem::Channel::Intensity || row.target.channel == wem::Channel::Color) &&
                row.target.sub == 0)
                rows.push_back(row);
        if (rows.size() != 2)
            return false;
        // Keyed in Stand where the model does not key them: an intensity
        // swelling to twice its rest and back, and a colour warming, so two
        // ranges that share no axis are on one graph.
        const u32 end = edit::ClipMs(document.clips[stand]);
        for (const edit::TrackRow& row : rows) {
            const wem::AnimChannel* channel = edit::FindChannel(document.models[model], row.target);
            const wem::SubTrack* track = channel ? edit::FindSubTrack(document.clips[stand], channel->id) : nullptr;
            if (track && !track->times.empty())
                continue;
            const edit::AnimCapture capture = edit::CaptureClips(
                document, model, edit::ClipsForTrack(document, model, stand, row.target, row.type));
            const std::vector<u8> rest = edit::RestValue(document, model, row);
            std::vector<u8> peak = rest;
            if (row.type == wem::geom::AttrType::F32) {
                f32 v = 0.0f;
                std::memcpy(&v, rest.data(), sizeof(v));
                v = std::max(v, 1.0f) * 2.0f;
                std::memcpy(peak.data(), &v, sizeof(v));
            } else if (row.type == wem::geom::AttrType::F32x3) {
                const Vector3f warm{1.0f, 0.55f, 0.2f};
                std::memcpy(peak.data(), &warm, sizeof(warm));
            }
            edit::WriteTrackKey(document, model, stand, row.target, row.type, 0, rest, rest);
            edit::WriteTrackKey(document, model, stand, row.target, row.type, end / 2, peak, rest);
            edit::WriteTrackKey(document, model, stand, row.target, row.type, end, rest, rest);
            session->Commit(edit::DiffClips(document, model, capture));
        }
        session->Selection().Set(n);
        ws.curveEditor_.OpenTool(rows);
        CurveWindow* tool = ws.curveEditor_.ToolWindow();
        if (!tool)
            return false;
        tool->SetNormalize(true);
        return true;
    }
    return false;
}

// AnimationTimeline::OpenKeysForShot's, behind the friend.
void shots::AnimationsShots::OpenKeys(AnimationTimeline& bar) {
    edit::EditSession* session = bar.ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::TimelineState& timeline = session->Timeline();
    const std::vector<u32>& nodes = session->Selection().Nodes();
    const std::vector<edit::TrackColumn> columns = bar.ColumnsNow(*session);
    if (columns.empty())
        return;
    std::vector<u32> firstHalf;
    for (usize c = 0; c < std::max<usize>(1, columns.size() / 2); ++c)
        firstHalf.push_back(columns[c].ms);
    timeline.keys = bar.KeysIn(*session, firstHalf);
    // Chosen on this node selection: the first frame must not clear it.
    bar.watchedSession_ = session;
    bar.watchedNodes_ = nodes;
    bar.watchedFilter_ = timeline.filter;
    bar.menuOnColumn_ = true;
    bar.menuMs_ = firstHalf.front();
    bar.openMenu_ = true;
    bar.shotHoldMenu_ = true;
}

namespace shots {

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    // The TVAnim Editor: its Move arrow and its Rotate ring, measured on the
    // still of each shot at 1280 on Kael'thas; held, for the plate, the key
    // the drag writes and the track bar that shows it.
    {.name = "edit-tvanim", .args = "--ui-shot-drag 365 410 425 410"},
    {.name = "edit-tvanim-turned", .args = "--ui-shot-drag 438 296 484 400"},
    {.name = "edit-tvanim-empty"},

    // The Animation group's drop-down, which at 1280 it shares with Tools.
    {.name = "edit-tvanim-ribbon"},

    // A layer animated on a global loop: the water elemental's, at the loop's
    // last frame, and three seconds into it.
    {.name = "edit-tvanim-loop", .model = "$SAMPLES/WaterElementalDE.wem"},
    {.id = "edit-tvanim-loop-ms",
     .name = "edit-tvanim-loop",
     .model = "$SAMPLES/WaterElementalDE.wem",
     .env = "WDX_ANIM_MS=3000"},
    {.name = "edit-preview-constraint"},

    // The Look group's Warcraft III button hovered, its tooltip; measured on
    // edit-preview-constraint at 1280 on Kael'thas.
    {.id = "edit-preview-look-hover",
     .name = "edit-preview-constraint",
     .args = "--ui-shot-pointer 1089 65"},

    // The Animations workspace (EDIT_MODE_ANIMATIONS_DESIGN.md §14), at 40 % of
    // Stand on the busiest bone, Kael'thas's root, unless the row says.
    {.name = "edit-anim"},

    // Another clip, playhead and node, by WDX_ANIM_CLIP, _MS and _NODE.
    {.id = "edit-anim-walk-hand",
     .name = "edit-anim",
     .env = "WDX_ANIM_CLIP=Walk\nWDX_ANIM_MS=300\nWDX_ANIM_NODE=Bone_ArmHand_R"},

    // The root's marker dragged right, from where edit-anim-move's selection
    // line puts it at 1280 on Kael'thas (643, 416).
    {.name = "edit-anim-move", .args = "--ui-shot-drag 643 416 700 416"},
    {.name = "edit-anim-start"},
    {.name = "edit-anim-new"},
    {.name = "edit-anim-dialog"},
    {.name = "edit-anim-dialog-multi"},
    {.name = "edit-anim-empty"},
    {.name = "edit-anim-keys"},
    {.name = "edit-anim-keyprops"},
    {.name = "edit-anim-panel"},
    {.name = "edit-anim-trail"},
    {.name = "edit-anim-frames"},

    // At 1280 the timeline's controls row has already folded into More.
    {.name = "edit-anim-fold"},
    {.name = "edit-anim-wheel-pose"},
    {.name = "edit-anim-createkey"},
    {.name = "edit-anim-multicopy"},
    {.name = "edit-anim-constraint"},

    // Auto IK under Move, each dragged from its marker as the shot's selection
    // line places it at 1280 on Kael'thas: the left foot (679, 518), its calf
    // (674, 478), the body (652, 557); and the hover plate over the foot.
    {.name = "edit-anim-auto-ik-reach", .args = "--ui-shot-drag 679 518 720 470"},
    {.id = "edit-anim-auto-ik-reach-hover",
     .name = "edit-anim-auto-ik-reach",
     .args = "--ui-shot-pointer 679 518"},
    {.name = "edit-anim-auto-ik-swivel", .args = "--ui-shot-drag 674 478 714 478"},
    {.name = "edit-anim-auto-ik-body", .args = "--ui-shot-drag 652 557 652 517"},

    // The IK section on Kael'thas's left foot, IK on and fitted in Stand.
    {.name = "edit-anim-ik-panel"},
    // The same on a Spline stage over the first long run of joints, and on an
    // Aim stage at the head.
    {.name = "edit-anim-ik-spline"},
    {.name = "edit-anim-ik-aim"},

    // Kael'thas carries no event object: the knight sample's footstep sound.
    {.name = "edit-anim-event", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},

    // The Curve Editor's, at 40 % of Stand.
    {.name = "edit-curves"},
    {.name = "edit-curves-track"},
    {.name = "edit-curves-rest"},
    {.name = "edit-curves-filters"},
    {.name = "edit-curves-default"},
    {.name = "edit-curves-clear"},
    {.name = "edit-curves-texture"},

    // A light, and visibility keyed in Stand, which Kael'thas lacks: the
    // Siegfried tank's exhaust.
    {.name = "edit-curves-normalized",
     .model = "$CORPUS/MDL/Iron Empire Siegfried Tank/Tank_Siegfried.mdx"},
    {.id = "edit-anim-panel-light",
     .name = "edit-anim-panel",
     .model = "$CORPUS/MDL/Iron Empire Siegfried Tank/Tank_Siegfried.mdx"},
    {.name = "edit-curves-visibility",
     .model = "$CORPUS/MDL/Iron Empire Siegfried Tank/Tank_Siegfried.mdx"},
    {.name = "edit-curves-visibility-multi",
     .model = "$CORPUS/MDL/Iron Empire Siegfried Tank/Tank_Siegfried.mdx"},

    // The knight's Events track with Add armed, and a click on its lane at
    // 1 s, measured on edit-curves-event.png at 1280.
    {.name = "edit-curves-event", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.id = "edit-curves-event-added",
     .name = "edit-curves-event",
     .args = "--ui-shot-drag 425 330 425 330 --ui-shot-drop",
     .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
};

} // namespace

const ShotScenario kAnimationsShots{"animations", kRows, &AnimationsShots::Open};

} // namespace shots

} // namespace whiteout::flakes
