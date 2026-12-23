// The Skin workspace's envelopes in the view (EDIT_MODE_SKIN_DESIGN.md §8.2): the
// edit, the preview, the handles and the tool that drags them.

#include "ui/workspaces/skin/skin_overlay.h"

#include "app/viewer_app.h"
#include "edit/anim_clip_read.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_scope.h"
#include "edit/edit_session.h"
#include "edit/node_view.h"
#include "imgui_gizmo.h"
#include "imgui_palette.h"
#include "imgui_theme.h"
#include "io/load_task.h"
#include "io/mdx_model_adapter.h"
#include "localization.h"
#include "renderer/camera.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/hotkeys.h"
#include "ui/services/node_overlay.h"
#include "ui/theme_ink.h"
#include "ui/widgets.h"

#include <whiteout/models/wem/skinning/generate.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace skinning = ::whiteout::models::wem::skinning;

/// The envelope's two outlines, and a handle (§8.2).
constexpr ImU32 kHandle = IM_COL32(255, 210, 90, 255);
constexpr ImU32 kHandleHot = IM_COL32(255, 255, 255, 255);
constexpr f32 kHandleRadius = 5.0f;

/// How many segments a ring of the capsule is drawn with.
constexpr u32 kRingSteps = 24;

Vector4f InnerColour() {
    return Vector4f{1.0f, 0.78f, 0.25f, 1.0f};
}

Vector4f OuterColour() {
    return Vector4f{0.35f, 0.72f, 1.0f, 1.0f};
}

/// The half of a line the model hides is a SECOND draw at a dimmer colour, not
/// an alpha: the line PSO does not blend (scene_overlay.h), so an alpha of 0.28
/// draws at full brightness and the ghost is no fainter than the line.
Vector4f Ghost(const Vector4f& colour) {
    constexpr f32 kGhost = 0.35f;
    return Vector4f{colour.x * kGhost, colour.y * kGhost, colour.z * kGhost, colour.w};
}

} // namespace

// ============================================================================
// Envelopes (§8.2)
// ============================================================================

wem::Envelope SkinOverlay::PrimaryEnvelope() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PrimaryBone() == wem::kInvalidNode)
        return {};
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const u32 bone = session->PrimaryBone();
    if (bone < mdl.nodes.size() && mdl.nodes.nodes[bone].skin.envelope.has_value())
        return *mdl.nodes.nodes[bone].skin.envelope;
    // The measured default walks every point of every mesh, and the panel and
    // the tool both ask for it every frame. It reads the skeleton and the
    // meshes' positions, which only a commit (or its undo) moves.
    const std::array<u64, 5> key{session->Serial(), bone, session->Revision(),
                                 session->MeshNumbering(), session->Numbering()};
    if (key != measuredKey_) {
        measured_ = edit::EnvelopeOf(mdl, session->AllPoints(), session->SkinPicks(), bone);
        measuredKey_ = key;
    }
    return measured_;
}

void SkinOverlay::SetEnvelope(const wem::Envelope& envelope) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PrimaryBone() == wem::kInvalidNode)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinSetupEdit setup = edit::SaveEnvelope(mdl, session->PrimaryBone(), envelope);
    if (!setup.empty())
        session->Commit(std::move(setup));
    PreviewEnvelopes(*session);
}

void SkinOverlay::BeginEnvelopeEdit() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (envelopeTyping_ || envelopeHandle_ != 0 || !session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const u32 bone = session->PrimaryBone();
    if (bone >= mdl.nodes.size())
        return;
    // What the bone's setup is before the field writes it live, as a handle's
    // press takes it.
    envelopeTyping_ = true;
    typingSerial_ = session->Serial();
    typingBone_ = bone;
    envelopeSetup_ = {};
    const u32 nodes[1]{bone};
    edit::CaptureSkinNodes(envelopeSetup_, mdl, nodes);
}

void SkinOverlay::WriteEnvelope(const wem::Envelope& envelope) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    // A change with no activation before it still gets its "before".
    BeginEnvelopeEdit();
    if (!envelopeTyping_ || typingSerial_ != session->Serial() || typingBone_ != session->PrimaryBone())
        return;
    session->Document().models[session->ModelIndex()].nodes.nodes[typingBone_].skin.envelope = envelope;
    PreviewEnvelopes(*session);
}

void SkinOverlay::EndEnvelopeEdit() {
    if (!envelopeTyping_)
        return;
    envelopeTyping_ = false;
    // Into the document the capture was taken from, whichever is active now.
    edit::EditSession* session = SessionOf(typingSerial_);
    if (!session) {
        envelopeSetup_ = {};
        return;
    }
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinSetupEdit setup = edit::MakeSkinSetupEdit(mdl, std::move(envelopeSetup_));
    envelopeSetup_ = {};
    if (!setup.empty())
        session->Commit(std::move(setup));
}

void SkinOverlay::ApplyEnvelopePreset(skinning::EnvelopePreset preset) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PrimaryBone() == wem::kInvalidNode)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    SetEnvelope(edit::MeasuredEnvelope(mdl, session->AllPoints(), session->SkinPicks(),
                                       session->PrimaryBone(), preset));
}

void SkinOverlay::ClearEnvelope() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PrimaryBone() == wem::kInvalidNode)
        return;
    CancelEnvelopePreview();
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::SkinSetupEdit setup = edit::ClearEnvelope(mdl, session->PrimaryBone());
    if (!setup.empty())
        session->Commit(std::move(setup));
}

void SkinOverlay::PreviewEnvelopes(edit::EditSession& session) {
    wem::Model& mdl = session.Document().models[session.ModelIndex()];
    // The FIRST preview captures; the ones after it write over their own
    // preview, so Esc still reaches what the document held before any of them.
    if (envelopePreview_ && previewSerial_ != session.Serial())
        CancelEnvelopePreview();
    if (envelopePreview_) {
        edit::RestoreSkin(mdl, envelopeCapture_);
    } else {
        previewSerial_ = session.Serial();
        envelopeCapture_ = {};
        const std::span<const skinning::PointTable> points = session.AllPoints();
        for (u32 mesh = 0; mesh < mdl.meshes.size() && mesh < points.size(); ++mesh) {
            edit::BrushDab whole;
            whole.points.resize(points[mesh].pointCount);
            for (u32 point = 0; point < points[mesh].pointCount; ++point)
                whole.points[point] = point;
            edit::CaptureDab(envelopeCapture_, mdl, mesh, points, whole);
        }
    }
    envelopePreview_ = true;
    envelopeBone_ = session.PrimaryBone();
    edit::SkinRun run =
        edit::ApplyEnvelopes(mdl, session.SkinPicks(), session.AllPoints(), {});
    lastResult_ = run.result;
    lastOp_ = edit::SkinOp::Rigid;
    session.MarkWritten();

    std::vector<u32> meshes;
    for (const edit::SkinCapture::MeshEntry& entry : envelopeCapture_.meshes)
        meshes.push_back(entry.mesh);
    SendLiveSkin(meshes);
}

void SkinOverlay::ApplyEnvelopeWeights() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    if (envelopePreview_ && previewSerial_ != session->Serial())
        CancelEnvelopePreview();
    if (!envelopePreview_)
        PreviewEnvelopes(*session);
    // The preview IS the write; Apply is the entry that pairs it with what was
    // there before it (§8.2, §13.1).
    edit::SkinEdit made = edit::MakeSkinEdit(mdl, std::move(envelopeCapture_));
    envelopeCapture_ = {};
    envelopePreview_ = false;
    envelopeBone_ = wem::kInvalidNode;
    if (made.empty())
        return;
    const std::vector<u32> meshes = MeshesOf(made);
    session->Commit(std::move(made));
    SendLiveSkin(meshes);
}

void SkinOverlay::CancelEnvelopePreview() {
    // The document the capture was TAKEN from, which after a tab switch is not
    // the active one: restoring one model's weights into another's meshes would
    // be a write no entry owns, in a document that never had a preview.
    edit::EditSession* session = SessionOf(previewSerial_);
    if (!session || !envelopePreview_) {
        envelopePreview_ = false;
        envelopeCapture_ = {};
        envelopeBone_ = wem::kInvalidNode;
        return;
    }
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::RestoreSkin(mdl, envelopeCapture_);
    std::vector<u32> meshes;
    for (const edit::SkinCapture::MeshEntry& entry : envelopeCapture_.meshes)
        meshes.push_back(entry.mesh);
    envelopeCapture_ = {};
    envelopePreview_ = false;
    envelopeBone_ = wem::kInvalidNode;
    session->MarkWritten();
    if (session == ctx_.app.Edit().Session())
        SendLiveSkin(meshes);
}

SkinOverlay::EnvelopeHandles SkinOverlay::DrawEnvelope(const edit::EditSession& session, u32 bone,
                                                       const wem::Envelope& envelope) {
    EnvelopeHandles handles;
    // Depth-tested like the Nodes BODIES (§8.2), which means the rule
    // `node_shapes.cpp` follows rather than a fixed test: the workspace's own
    // Show setting decides. It matters here -- the Skin workspace opens with
    // the rig x-ray, and a capsule that insisted on the depth test would be the
    // one line set in the viewport the model was allowed to hide.
    const bool always = session.SkinView().depth == static_cast<u8>(edit::SkeletonDepth::Always);
    const renderer::OverlayDepth solid =
        always ? renderer::OverlayDepth::Always : renderer::OverlayDepth::Front;
    const wem::Model& mdl = session.Document().models[session.ModelIndex()];
    const skinning::BoneSegments segments = skinning::BuildBoneSegments(mdl.nodes, {});
    const skinning::BoneSegments::Segment* found = nullptr;
    for (const skinning::BoneSegments::Segment& segment : segments.segments) {
        if (segment.bone == bone) {
            found = &segment;
            break;
        }
    }
    if (found == nullptr)
        return handles;

    // A frame across the segment, for the rings and for where the handles sit.
    Vector3f along{found->end.x - found->start.x, found->end.y - found->start.y,
                   found->end.z - found->start.z};
    if (along.length_squared() <= 1e-10f)
        along = Vector3f{0, 0, 1};
    along = along.normalized();
    const Vector3f eye = EyeInDocument();
    Vector3f side = ::whiteout::cross(along, found->start - eye);
    if (side.length_squared() <= 1e-10f)
        side = ::whiteout::cross(along, Vector3f{0, 0, 1});
    if (side.length_squared() <= 1e-10f)
        side = ::whiteout::cross(along, Vector3f{1, 0, 0});
    side = side.normalized();
    const Vector3f up = ::whiteout::cross(along, side).normalized();

    renderer::SceneOverlay& overlay = ctx_.app.Service().Scene().Overlay();
    const auto ring = [&](const Vector3f& centre, f32 radius, const Vector4f& colour) {
        if (!(radius > 0.0f))
            return;
        Vector3f last{0, 0, 0};
        for (u32 step = 0; step <= kRingSteps; ++step) {
            const f32 angle = 6.2831853f * static_cast<f32>(step) / static_cast<f32>(kRingSteps);
            const f32 c = std::cos(angle) * radius;
            const f32 s = std::sin(angle) * radius;
            const Vector3f at = ::whiteout::transform_point(
                Vector3f{centre.x + side.x * c + up.x * s, centre.y + side.y * c + up.y * s,
                         centre.z + side.z * c + up.z * s},
                toRender_);
            if (step != 0) {
                // In the scene and depth-tested, like the Nodes bodies (§8.2).
                overlay.AddLine(last, at, colour, solid);
                if (!always)
                    overlay.AddLine(last, at, Ghost(colour), renderer::OverlayDepth::Behind);
            }
            last = at;
        }
    };
    const auto rail = [&](f32 startRadius, f32 endRadius, const Vector4f& colour) {
        for (u32 half = 0; half < 2; ++half) {
            const Vector3f axis = half == 0 ? side : up;
            for (i32 sign = -1; sign <= 1; sign += 2) {
                const f32 s = static_cast<f32>(sign);
                const Vector3f a = ::whiteout::transform_point(
                    Vector3f{found->start.x + axis.x * startRadius * s,
                             found->start.y + axis.y * startRadius * s,
                             found->start.z + axis.z * startRadius * s},
                    toRender_);
                const Vector3f b = ::whiteout::transform_point(
                    Vector3f{found->end.x + axis.x * endRadius * s,
                             found->end.y + axis.y * endRadius * s,
                             found->end.z + axis.z * endRadius * s},
                    toRender_);
                overlay.AddLine(a, b, colour, solid);
                if (!always)
                    overlay.AddLine(a, b, Ghost(colour), renderer::OverlayDepth::Behind);
            }
        }
    };
    ring(found->start, envelope.innerStart, InnerColour());
    ring(found->end, envelope.innerEnd, InnerColour());
    ring(found->start, envelope.outerStart, OuterColour());
    ring(found->end, envelope.outerEnd, OuterColour());
    rail(envelope.innerStart, envelope.innerEnd, InnerColour());
    rail(envelope.outerStart, envelope.outerEnd, OuterColour());

    // The four handles, on the camera-facing plane through each end (§8.2).
    const f32 radii[4]{envelope.innerStart, envelope.outerStart, envelope.innerEnd,
                       envelope.outerEnd};
    for (u32 i = 0; i < 4; ++i) {
        const Vector3f& centre = i < 2 ? found->start : found->end;
        const Vector3f at = ::whiteout::transform_point(
            Vector3f{centre.x + side.x * radii[i], centre.y + side.y * radii[i],
                     centre.z + side.z * radii[i]},
            toRender_);
        f32 depth = 0.0f;
        handles.shown[i] = tools::WorldToScreen(camera_, at, &handles.at[i], &depth);
    }
    return handles;
}

bool SkinOverlay::RunEnvelopeTool(edit::EditSession& session, bool blocked) {
    const u32 bone = session.PrimaryBone();
    // Changing the primary bone without applying puts the preview back (§8.2).
    if (envelopePreview_ && envelopeBone_ != bone)
        CancelEnvelopePreview();
    if (bone == wem::kInvalidNode)
        return false;

    wem::Envelope envelope = PrimaryEnvelope();
    const EnvelopeHandles handles = DrawEnvelope(session, bone, envelope);
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    if (bone >= session.Document().models[session.ModelIndex()].nodes.size())
        return false;

    if (envelopeHandle_ != 0 && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        // Esc during a drag puts the HANDLE back, as every gesture does
        // (§2.4), with no entry: the saved setup is what it was at the press,
        // no envelope saved included. The preview weights follow it.
        envelopeHandle_ = 0;
        if (bone < session.Document().models[session.ModelIndex()].nodes.size()) {
            session.Document().models[session.ModelIndex()].nodes.nodes[bone].skin.envelope =
                envelopeSaved_;
            session.MarkWritten();
            PreviewEnvelopes(session);
        }
        envelopeSetup_ = {};
        return true;
    }
    // Esc meant for a text field is the field's (C26): the bone filter, a set's
    // name, a radius typed into the panel.
    const bool keysFree = !io.WantTextInput && !ImGui::IsAnyItemActive();
    if (envelopePreview_ && envelopeHandle_ == 0 && keysFree &&
        hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        CancelEnvelopePreview();
        return true;
    }

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    i32 hot = -1;
    for (u32 i = 0; i < 4; ++i) {
        if (!handles.shown[i])
            continue;
        const f32 dx = mouse.x - handles.at[i].x;
        const f32 dy = mouse.y - handles.at[i].y;
        const bool under = !blocked && std::sqrt(dx * dx + dy * dy) <= kHandleRadius * 2.0f;
        if (under && hot < 0)
            hot = static_cast<i32>(i);
        dl->AddCircleFilled(handles.at[i], kHandleRadius,
                            under || envelopeHandle_ == i + 1 ? kHandleHot : kHandle, 12);
    }

    if (envelopeHandle_ == 0) {
        if (blocked || hot < 0 || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            return hot >= 0;
        envelopeHandle_ = static_cast<u8>(hot + 1);
        envelopeBefore_ = envelope;
        // What the bone's setup was before the drag writes it live: the
        // release's entry is made against THIS, since by then the node already
        // holds what the drag wrote.
        const wem::Model& held = session.Document().models[session.ModelIndex()];
        envelopeSaved_ = held.nodes.nodes[bone].skin.envelope;
        envelopeSetup_ = {};
        const u32 nodes[1]{bone};
        edit::CaptureSkinNodes(envelopeSetup_, held, nodes);
        return true;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        // The release is what commits: one `SkinSetupEdit` per drag (§8.2).
        envelopeHandle_ = 0;
        wem::Model& mdl = session.Document().models[session.ModelIndex()];
        mdl.nodes.nodes[bone].skin.envelope = envelope;
        edit::SkinSetupEdit setup = edit::MakeSkinSetupEdit(mdl, std::move(envelopeSetup_));
        envelopeSetup_ = {};
        if (!setup.empty())
            session.Commit(std::move(setup));
        return true;
    }

    // The drag, measured on the camera-facing plane through the segment's end:
    // how far the pointer is from the end, in the model's units.
    const skinning::BoneSegments segments = skinning::BuildBoneSegments(
        session.Document().models[session.ModelIndex()].nodes, {});
    const skinning::BoneSegments::Segment* found = nullptr;
    for (const skinning::BoneSegments::Segment& segment : segments.segments) {
        if (segment.bone == bone) {
            found = &segment;
            break;
        }
    }
    if (found == nullptr)
        return true;
    const u32 which = envelopeHandle_ - 1u;
    const Vector3f& centre = which < 2 ? found->start : found->end;
    const Vector3f at = ::whiteout::transform_point(centre, toRender_);
    ImVec2 screen;
    f32 depth = 0.0f;
    if (!tools::WorldToScreen(camera_, at, &screen, &depth))
        return true;
    const f32 perUnit = tools::PixelsPerUnit(camera_, at);
    if (!(perUnit > 0.0f))
        return true;
    const f32 dx = mouse.x - screen.x;
    const f32 dy = mouse.y - screen.y;
    const f32 radius = std::max(0.0f, std::sqrt(dx * dx + dy * dy) / perUnit);

    switch (which) {
    case 0:
        envelope.innerStart = std::min(radius, envelope.outerStart);
        break;
    case 1:
        envelope.outerStart = std::max(radius, envelope.innerStart);
        break;
    case 2:
        envelope.innerEnd = std::min(radius, envelope.outerEnd);
        break;
    default:
        envelope.outerEnd = std::max(radius, envelope.innerEnd);
        break;
    }
    // Live: the weights under the envelope follow the handle, and Apply is only
    // what commits them (§8.2).
    wem::Model& mdl = session.Document().models[session.ModelIndex()];
    mdl.nodes.nodes[bone].skin.envelope = envelope;
    PreviewEnvelopes(session);
    return true;
}

} // namespace whiteout::flakes
